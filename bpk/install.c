#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <hash.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "source.h"

static char *main_root;

char *sroot_of(const struct source *s)
{
	return fmt("%s/var/lib/bpk/roots/%s", main_root, s->name);
}

static char *meta_dir(void)
{
	return fmt("%s/var/lib/bpk/foreign", root);
}

struct fpkg *read_installed(size_t *n)
{
	char *dir = meta_dir();
	struct buf all = { 0 };
	int count, i;
	char **names = dir_names(dir, &count);
	*n = 0;
	for (i = 0; i < count; i++) {
		char *path = fmt("%s/%s", dir, names[i]), *text = read_file(path);
		if (text)
			bput(&all, text, strlen(text));
		free(text);
		free(path);
		free(names[i]);
	}
	free(names);
	free(dir);
	if (!all.s)
		bput(&all, "", 0);
	return parse_index(all.s, n);
}

static int sha256_hex_of(const unsigned char *p, size_t n, const char *want)
{
	unsigned char d[32];
	char hex[65];
	int i;
	hash_once(HASH_SHA256, p, n, d);
	for (i = 0; i < 32; i++)
		snprintf(hex + 2 * i, 3, "%02x", d[i]);
	return strcmp(hex, want) ? -1 : 0;
}

static int write_bytes(const char *path, const unsigned char *p, size_t n)
{
	FILE *f = fopen(path, "w");
	int ok = f && fwrite(p, 1, n, f) == n;
	if (f && fclose(f))
		ok = 0;
	return ok ? 0 : -1;
}

static int untar(const char *archive, const char *dir, const char *owners)
{
	char *argv[] = { "tar", owners ? "-xvvf" : "-xf", (char *)archive, "-C", (char *)dir, NULL };
	mkdir_p(dir, 0755);
	return run(argv, owners);
}

static void move_control(const char *staging, const char *scripts)
{
	DIR *d = opendir(staging);
	struct dirent *e;
	if (!d)
		return;
	mkdir_p(scripts, 0755);
	while ((e = readdir(d))) {
		static const char *const names[] = { ".PKGINFO", ".INSTALL", ".MTREE", ".BUILDINFO", ".CHANGELOG" };
		char *from, *to;
		size_t i;
		for (i = 0; i < sizeof names / sizeof *names && strcmp(e->d_name, names[i]); i++)
			;
		if (i == sizeof names / sizeof *names)
			continue;
		from = fmt("%s/%s", staging, e->d_name);
		to = fmt("%s/%s", scripts, e->d_name);
		if (rename(from, to) < 0)
			die("%s: %s", from, strerror(errno));
		free(from);
		free(to);
	}
	closedir(d);
}

static int deb_unpack(const char *file, const char *tmp, const char *staging, const char *scripts, const char *owners)
{
	char *list = fmt("%s/members", tmp), *text, *line, *next;
	char *targv[] = { "ar", "t", (char *)file, NULL };
	int data = 0, ctl = 0;
	if (run(targv, list) || !(text = read_file(list)))
		return -1;
	for (line = text; *line; line = next) {
		char *out;
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		else
			next = line + strlen(line);
		if (strncmp(line, "data.tar", 8) && strncmp(line, "control.tar", 11))
			continue;
		out = fmt("%s/%s", tmp, line);
		{
			char *pargv[] = { "ar", "p", (char *)file, line, NULL };
			int bad = run(pargv, out) || untar(out, *line == 'd' ? staging : scripts, *line == 'd' ? owners : NULL);
			unlink(out);
			free(out);
			if (bad) {
				free(text);
				return -1;
			}
		}
		if (*line == 'd')
			data++;
		else
			ctl++;
	}
	free(text);
	unlink(list);
	free(list);
	return data == 1 && ctl == 1 ? 0 : -1;
}

static int arch_check(struct source *s, const struct fpkg *p, const char *file)
{
	size_t len, slen;
	unsigned char *data = read_bin(file, &len), *sig;
	int r;
	if (!data)
		return -1;
	sig = xmalloc(strlen(p->f[F_EXTRA]) + 1);
	slen = b64_decode(p->f[F_EXTRA], sig, strlen(p->f[F_EXTRA]));
	r = slen ? pgp_verify(keys_named(mirror_keys_for(s, p->f[F_URL])), data, len, sig, slen) : -1;
	free(sig);
	free(data);
	return r;
}

static int apk_unpack(struct source *s, const struct fpkg *p, const char *file, const char *tmp, const char *staging,
		      const char *scripts, const char *owners)
{
	char *mpath = fmt("%s/members", tmp), *mtext, *ln, *ctlpart = fmt("%s/ctl.tar.gz", tmp);
	char *datapart = fmt("%s/data.tar.gz", tmp), *info, *dh;
	char *argv[] = { "gzip", "--members", (char *)file, NULL };
	unsigned long long off[4];
	unsigned char *data, d[20];
	size_t len, start;
	char hex[41];
	int n = 0, i, r = -1;
	(void)s;
	data = NULL;
	info = NULL;
	if (run(argv, mpath) || !(mtext = read_file(mpath)))
		goto out;
	for (ln = mtext; *ln && n < 4; ln = strchr(ln, '\n') ? strchr(ln, '\n') + 1 : ln + strlen(ln))
		off[n++] = strtoull(ln, NULL, 10);
	free(mtext);
	if (!(data = read_bin(file, &len)) || n < 2 || n > 3 || off[n - 1] != len)
		goto out;
	start = n == 3 ? off[0] : 0;
	hash_once(HASH_SHA1, data + start, off[n - 2] - start, d);
	for (i = 0; i < 20; i++)
		snprintf(hex + 2 * i, 3, "%02x", d[i]);
	if (strncmp(p->f[F_HASH], "sha1ctl:", 8) || strcmp(p->f[F_HASH] + 8, hex))
		goto out;
	if (write_bytes(ctlpart, data + start, off[n - 2] - start) || untar(ctlpart, scripts, NULL))
		goto out;
	{
		char *ip = fmt("%s/.PKGINFO", scripts);
		info = read_file(ip);
		free(ip);
	}
	dh = info ? strstr(info, "\ndatahash = ") : NULL;
	if (dh && strlen(dh + 12) >= 64 && (dh[12 + 64] == '\n' || !dh[12 + 64])) {
		dh[12 + 64] = 0;
		if (!sha256_hex_of(data + off[n - 2], len - off[n - 2], dh + 12) &&
		    !write_bytes(datapart, data + off[n - 2], len - off[n - 2]) && !untar(datapart, staging, owners))
			r = 0;
	}
out:
	free(info);
	free(data);
	unlink(mpath);
	unlink(ctlpart);
	unlink(datapart);
	free(mpath);
	free(ctlpart);
	free(datapart);
	return r;
}

static void split_version(const char *v, char **ver, char **rel)
{
	const char *dash = strrchr(v, '-');
	*ver = dash ? fmt("%.*s", (int)(dash - v), v) : xstrdup(v);
	*rel = xstrdup(dash ? dash + 1 : "");
}

enum { PRE_INSTALL, POST_INSTALL, PRE_UPGRADE, POST_UPGRADE, PRE_REMOVE, POST_REMOVE };

static void hook(struct source *s, const char *dir, const char *pkg, int phase, const char *ver, const char *old)
{
	static const char *const deb[][2] = { { "preinst", "install" }, { "postinst", "configure" }, { "preinst", "upgrade" },
					      { "postinst", "configure" }, { "prerm", "remove" }, { "postrm", "remove" } };
	static const char *const arch[] = { "pre_install", "post_install", "pre_upgrade", "post_upgrade", "pre_remove",
					    "post_remove" };
	static const char *const apk[] = { ".pre-install", ".post-install", ".pre-upgrade", ".post-upgrade", ".pre-deinstall",
					   ".post-deinstall" };
	const char *saved = root;
	char *script, *host, *argv[10];
	int n = 0, status;
	pid_t pid;
	if (noscripts)
		return;
	if (!strcmp(s->type, "deb"))
		script = fmt("%s/%s", dir, deb[phase][0]);
	else if (!strcmp(s->type, "arch"))
		script = fmt("%s/.INSTALL", dir);
	else
		script = fmt("%s/%s", dir, apk[phase]);
	host = fmt("%s%s", root, script);
	if (access(host, F_OK) < 0) {
		free(host);
		free(script);
		return;
	}
	free(host);
	if (!strcmp(s->type, "deb")) {
		argv[n++] = script;
		argv[n++] = (char *)deb[phase][1];
		if (phase == PRE_UPGRADE || phase == POST_UPGRADE)
			argv[n++] = (char *)old;
	} else if (!strcmp(s->type, "arch")) {
		argv[n++] = "sh";
		argv[n++] = "-c";
		argv[n++] = "command -v vercmp > /dev/null 2>&1 || vercmp() { /run/host/bin/bpk vercmp arch \"$@\"; }; . \"$1\"; f=$2; shift 2; command -v $f > /dev/null 2>&1 || exit 0; $f \"$@\"";
		argv[n++] = "sh";
		argv[n++] = script;
		argv[n++] = (char *)arch[phase];
		argv[n++] = (char *)(phase >= PRE_REMOVE ? old : ver);
		if (phase == PRE_UPGRADE || phase == POST_UPGRADE)
			argv[n++] = (char *)old;
	} else {
		argv[n++] = script;
		argv[n++] = (char *)(phase >= PRE_REMOVE ? old : ver);
		if (phase == PRE_UPGRADE || phase == POST_UPGRADE)
			argv[n++] = (char *)old;
	}
	argv[n] = NULL;
	fflush(NULL);
	root = main_root;
	pid = fork();
	if (pid == 0) {
		if (!strcmp(s->type, "deb")) {
			setenv("DPKG_MAINTSCRIPT_PACKAGE", pkg, 1);
			setenv("DPKG_MAINTSCRIPT_NAME", deb[phase][0], 1);
			setenv("DEBIAN_FRONTEND", "noninteractive", 1);
		}
		run_script(s, argv);
		_exit(127);
	}
	root = saved;
	while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
		const char *what = !strcmp(s->type, "arch") ? arch[phase] : script + strlen(dir) + 1;
		int code = pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		if ((phase == PRE_INSTALL || phase == PRE_UPGRADE) && code != 127)
			die("%s/%s: the %s script failed, nothing was installed", s->name, pkg, what);
		warn("%s/%s: the %s script %s", s->name, pkg, what,
		     code == 127 ? "needs a program this source does not have yet" : "failed");
	}
	free(script);
}

static char *view_path(const char *path)
{
	return xstrdup(path + strlen(root));
}

static long account_id(const char *file, const char *name)
{
	char *path = fmt("%s/etc/%s", root, file), *text = read_file(path), *line = text;
	size_t n = strlen(name);
	long id = -1;
	for (; line && *line && id < 0; line += *line == '\n') {
		if (!strncmp(line, name, n) && line[n] == ':') {
			char *second = strchr(line + n + 1, ':');
			if (second)
				id = atol(second + 1);
		}
		line += strcspn(line, "\n");
	}
	free(text);
	free(path);
	return id;
}

static void give_owners(const char *list)
{
	char *text = geteuid() ? NULL : read_file(list), *line, *next;
	for (line = text; line && *line; line = next) {
		char *f[6], *user, *group;
		struct stat st;
		int i;
		long uid, gid;
		char *path;
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = 0;
		for (i = 0, f[0] = line; i < 5; i++) {
			f[i + 1] = f[i] + strcspn(f[i], " ");
			if (!*f[i + 1])
				break;
			*f[i + 1]++ = 0;
			if (i < 4)
				f[i + 1] += strspn(f[i + 1], " ");
		}
		if (i < 5 || (*line != '-' && *line != 'd') || !(group = strchr(f[1], '/')))
			continue;
		user = f[1];
		*group++ = 0;
		if (!strcmp(user, "root") && !strcmp(group, "root"))
			continue;
		uid = account_id("passwd", user);
		gid = account_id("group", group);
		path = fmt("%s/%s", root, f[5]);
		if ((uid > 0 || gid > 0) && lstat(path, &st) == 0 && !S_ISLNK(st.st_mode) &&
		    lchown(path, uid < 0 ? 0 : uid, gid < 0 ? 0 : gid) == 0)
			chmod(path, st.st_mode & 07777);
		free(path);
	}
	free(text);
}

static void install_fpkg(struct source *s, const struct fpkg *fp, char **batch, int nbatch, const char *old)
{
	const char *url = fp->f[F_URL], *base = strrchr(url, '/');
	char *cachedir = fmt("%s/var/cache/bpk/%s", main_root, s->name), *file, *tmp, *staging, *scripts, *owners;
	char *tmpbase = fmt("%s/var/lib/bpk/tmp", root);
	unsigned long long size = strtoull(fp->f[F_SIZE], NULL, 10);
	struct walk w;
	struct pkg *p;
	struct buf line = { 0 };
	struct fpkg built;
	char *builtdir = NULL;
	int ok;
	if (!base || !base[1] || base[1] == '.')
		die("%s: bad package URL %s", fp->f[F_NAME], url);
	mkdir_p(cachedir, 0755);
	file = fmt("%s/%s", cachedir, base + 1);
	if (is_aur(fp)) {
		char *aurcache = fmt("%s/aur", cachedir);
		built = *fp;
		free(file);
		file = aur_build(s, fp, aurcache, main_root);
		builtdir = xstrdup(file);
		fp = &built;
		size = 0;
		free(aurcache);
	} else if (!strncmp(fp->f[F_HASH], "sha256:", 7)) {
		char hex[65];
		struct stat st;
		if (stat(file, &st) < 0 || (unsigned long long)st.st_size != size || hash_file(file, hex) < 0 ||
		    strcmp(hex, fp->f[F_HASH] + 7)) {
			if (fetch_checked(url, file, size, fp->f[F_HASH] + 7))
				die("%s: download failed", fp->f[F_NAME]);
		}
	} else if (fetch_max(url, file, size ? size : FETCH_MAX))
		die("%s: download failed", url);
	tmp = make_temp_dir(tmpbase);
	staging = fmt("%s/root", tmp);
	scripts = fmt("%s/scripts", tmp);
	owners = fmt("%s/owners", tmp);
	mkdir_p(staging, 0755);
	mkdir_p(scripts, 0755);
	{
		char *copy = fmt("%s/pkg", tmp), hex[65];
		struct stat st;
		copy_file(file, copy);
		if (stat(copy, &st) < 0 || (size && (unsigned long long)st.st_size != size) ||
		    (!strncmp(fp->f[F_HASH], "sha256:", 7) && (hash_file(copy, hex) < 0 || strcmp(hex, fp->f[F_HASH] + 7)))) {
			rm_rf(tmp);
			unlink(file);
			die("%s: the package does not match its signed index", fp->f[F_NAME]);
		}
		free(file);
		file = copy;
	}
	if (!strcmp(s->type, "deb"))
		ok = !deb_unpack(file, tmp, staging, scripts, owners);
	else if (!strcmp(s->type, "arch")) {
		if (!is_aur(fp) && arch_check(s, fp, file)) {
			unlink(fmt("%s/%s", cachedir, base + 1));
			rm_rf(tmp);
			die("%s: no valid signature from the keys of %s", fp->f[F_NAME], mirror_keys_for(s, fp->f[F_URL]));
		}
		ok = !untar(file, staging, owners);
	}
	else
		ok = !apk_unpack(s, fp, file, tmp, staging, scripts, owners);
	if (!ok) {
		unlink(fmt("%s/%s", cachedir, base + 1));
		rm_rf(tmp);
		die("%s: the package does not match its signed index or cannot be unpacked", fp->f[F_NAME]);
	}
	if (!strcmp(s->type, "arch"))
		move_control(staging, scripts);
	p = calloc(1, sizeof *p);
	if (!p)
		die("out of memory");
	p->name = xstrdup(fp->f[F_NAME]);
	split_version(fp->f[F_VERSION], &p->version, &p->release);
	p->desc = xstrdup(fp->f[F_DESC]);
	memset(&w, 0, sizeof w);
	w.p = p;
	w.base = staging;
	walk_tree(&w, "");
	p->size = w.size;
	{
		static const char *const placeholders[] = { "passwd", "group", "resolv.conf", "hosts", "hostname", "localtime" };
		unsigned i;
		for (i = 0; i < sizeof placeholders / sizeof *placeholders; i++) {
			char *mine = fmt("%s/etc/%s", staging, placeholders[i]), *there = fmt("%s/etc/%s", root, placeholders[i]);
			struct stat st;
			if (lstat(mine, &st) == 0 && lstat(there, &st) == 0 && S_ISREG(st.st_mode) && !st.st_size)
				unlink(there);
			free(mine);
			free(there);
		}
	}
	{
		char *vs = view_path(scripts);
		hook(s, vs, fp->f[F_NAME], old ? PRE_UPGRADE : PRE_INSTALL, fp->f[F_VERSION], old);
		free(vs);
	}
	install_staged(staging, p, batch, nbatch);
	give_owners(owners);
	{
		char *dst = fmt("%s/var/lib/bpk/scripts/%s", root, fp->f[F_NAME]), *dir = fmt("%s/var/lib/bpk/scripts", root);
		mkdir_p(dir, 0755);
		rm_rf(dst);
		if (rename(scripts, dst) < 0)
			die("%s: %s", dst, strerror(errno));
		free(dst);
		free(dir);
	}
	{
		char *md = meta_dir(), *mp = fmt("%s/%s", md, fp->f[F_NAME]);
		mkdir_p(md, 0755);
		struct fpkg rec = *fp;
		if (is_aur(fp) && fp->f[F_EXTRA][3]) {
			rec.f[F_DEPENDS] = fp->f[F_EXTRA] + 4;
			rec.f[F_EXTRA] = "aur";
		}
		ix_add(&line, &rec);
		write_atomic(mp, line.s, line.len);
		free(md);
		free(mp);
	}
	free(line.s);
	rm_rf(tmp);
	free(tmp);
	free(staging);
	free(scripts);
	free(owners);
	free(file);
	free(cachedir);
	free(tmpbase);
	if (builtdir)
		unlink(builtdir);
	free(builtdir);
}

static char **read_auto(int *n)
{
	char *path = fmt("%s/var/lib/bpk/auto", root), *text = read_file(path), *c, **v;
	for (c = text; c && *c; c++)
		if (*c == '\n')
			*c = ' ';
	v = split_words(text, n);
	free(text);
	free(path);
	return v;
}

static void write_auto(char **v, int n)
{
	char *path = fmt("%s/var/lib/bpk/auto", root);
	struct buf b = { 0 };
	int i;
	for (i = 0; i < n; i++)
		if (v[i])
			bprintf(&b, "%s\n", v[i]);
	write_atomic(path, b.s ? b.s : "", b.len);
	free(b.s);
	free(path);
}

static void drop_auto(char **v, int n, const char *name)
{
	int i;
	for (i = 0; i < n; i++)
		if (v[i] && !strcmp(v[i], name)) {
			free(v[i]);
			v[i] = NULL;
		}
}

static char *atom_name(const char *spec)
{
	return fmt("%.*s", (int)strcspn(spec, "<>=~"), spec);
}

static char **source_holds(const struct source *s, int *n)
{
	char **v = xmalloc((nholds + 1) * sizeof *v);
	size_t l = strlen(s->name);
	int i;
	*n = 0;
	for (i = 0; i < nholds; i++)
		if (!strncmp(holds[i], s->name, l) && holds[i][l] == '/')
			v[(*n)++] = holds[i] + l + 1;
	return v;
}

static int in_base;

static void run_trigger(struct source *s, const char *pkg, const char *info, time_t start)
{
	char *script = fmt("/var/lib/bpk/scripts/%s/.trigger", pkg), *mark = fmt("%s/var/lib/bpk/scripts/%s/.triggered", root, pkg);
	char *line = strstr(info, "\ntriggers = "), *list, *pat, *save, **argv = xmalloc(2 * sizeof *argv);
	const char *saved = root;
	int n = 1, first = access(mark, F_OK) < 0, due = first, status = 0, fd;
	pid_t pid;
	argv[0] = script;
	list = line ? fmt("%.*s", (int)strcspn(line + 12, "\n"), line + 12) : xstrdup("");
	for (pat = strtok_r(list, " ", &save); pat; pat = strtok_r(NULL, " ", &save)) {
		int changed_only = *pat == '+';
		char *full = fmt("%s%s", root, pat + changed_only);
		glob_t g;
		size_t i;
		if (glob(full, 0, NULL, &g) == 0) {
			argv = xrealloc(argv, (n + g.gl_pathc + 1) * sizeof *argv);
			for (i = 0; i < g.gl_pathc; i++) {
				struct stat st;
				if (stat(g.gl_pathv[i], &st) < 0 || !S_ISDIR(st.st_mode))
					continue;
				due |= (time_t)st.st_ctime >= start;
				if (first || !changed_only || (time_t)st.st_ctime >= start)
					argv[n++] = view_path(g.gl_pathv[i]);
			}
			globfree(&g);
		}
		free(full);
	}
	argv[n] = NULL;
	if (due && n > 1) {
		fflush(NULL);
		root = main_root;
		if ((pid = fork()) == 0) {
			run_script(s, argv);
			_exit(127);
		}
		root = saved;
		while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		if (pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status))
			warn("%s/%s: the trigger script failed", s->name, pkg);
		else if ((fd = open(mark, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) >= 0)
			close(fd);
	}
	while (n > 1)
		free(argv[--n]);
	free(argv);
	free(list);
	free(mark);
	free(script);
}

static void run_triggers(struct source *s, time_t start)
{
	char *dir = fmt("%s/var/lib/bpk/scripts", root), **names;
	int n, i;
	if (!noscripts && !in_base && !strcmp(s->type, "apk")) {
		names = dir_names(dir, &n);
		for (i = 0; i < n; i++) {
			char *trigger = fmt("%s/%s/.trigger", dir, names[i]), *path = fmt("%s/%s/.PKGINFO", dir, names[i]);
			char *info = access(trigger, X_OK) == 0 ? read_file(path) : NULL;
			if (info)
				run_trigger(s, names[i], info, start);
			free(info);
			free(trigger);
			free(path);
			free(names[i]);
		}
		free(names);
	}
	free(dir);
}

static void run_pending(struct source *s, const char *pending, struct fpkg *inst, size_t ninst)
{
	char *text = read_file(pending), *line, *next;
	size_t m;
	if (!text)
		return;
	for (line = text; *line; line = next) {
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = 0;
		for (m = 0; m < ninst; m++)
			if (!strcmp(inst[m].f[F_NAME], line)) {
				char *dir = fmt("/var/lib/bpk/scripts/%s", line);
				hook(s, dir, line, POST_INSTALL, inst[m].f[F_VERSION], NULL);
				free(dir);
			}
	}
	free(text);
	unlink(pending);
}

static void post_range(struct source *s, struct fpkg *ix, long *plan, struct fpkg *inst, size_t ninst, size_t from,
		       size_t to)
{
	size_t k, m;
	for (k = from; k < to; k++) {
		const struct fpkg *fp = &ix[plan[k]];
		const char *old = NULL;
		char *dir = fmt("/var/lib/bpk/scripts/%s", fp->f[F_NAME]);
		for (m = 0; m < ninst; m++)
			if (!strcmp(inst[m].f[F_NAME], fp->f[F_NAME]))
				old = inst[m].f[F_VERSION];
		hook(s, dir, fp->f[F_NAME], old ? POST_UPGRADE : POST_INSTALL, fp->f[F_VERSION], old);
		free(dir);
	}
}

static int was_installed(const struct fpkg *inst, size_t ninst, const char *name)
{
	size_t m;
	for (m = 0; m < ninst; m++)
		if (!strcmp(inst[m].f[F_NAME], name))
			return 1;
	return 0;
}

static int arch_hooks(struct source *s, struct fpkg *ix, long *plan, struct fpkg *inst, size_t ninst, size_t from,
		      size_t to, int pre)
{
	char **names;
	int *ops, r;
	size_t k;
	struct alpm *a;
	if (noscripts || strcmp(s->type, "arch") || to <= from)
		return 0;
	names = xmalloc((to - from + 1) * sizeof *names);
	ops = xmalloc((to - from + 1) * sizeof *ops);
	for (k = from; k < to; k++) {
		names[k - from] = ix[plan[k]].f[F_NAME];
		ops[k - from] = was_installed(inst, ninst, names[k - from]) ? OP_UPGRADE : OP_INSTALL;
	}
	a = alpm_open(s, names, ops, to - from);
	r = alpm_run(a, main_root, pre);
	alpm_close(a);
	free(names);
	free(ops);
	return r;
}

static void post_segment(struct source *s, struct fpkg *ix, long *plan, size_t count, struct fpkg *inst, size_t ninst,
			 size_t from, size_t to, const char *pending)
{
	struct buf rest = { 0 };
	size_t k;
	post_range(s, ix, plan, inst, ninst, from, to);
	arch_hooks(s, ix, plan, inst, ninst, from, to, 0);
	for (k = to; k < count; k++) {
		bput(&rest, ix[plan[k]].f[F_NAME], strlen(ix[plan[k]].f[F_NAME]));
		bput(&rest, "\n", 1);
	}
	if (rest.len && !noscripts)
		write_atomic(pending, rest.s, rest.len);
	else
		unlink(pending);
	free(rest.s);
}

static int offers(const struct fpkg *p, const char *name)
{
	size_t l = strlen(name);
	const char *t = p->f[F_PROVIDES];
	if (!strcmp(p->f[F_NAME], name))
		return 1;
	for (; t && (t = strstr(t, name)); t += l)
		if ((t == p->f[F_PROVIDES] || t[-1] == ' ' || t[-1] == ',') && strchr(" \t,=(<>", t[l]))
			return 1;
	return 0;
}

static int has_shell(const char *sroot)
{
	char *a = fmt("%s/usr/bin/sh", sroot), *b = fmt("%s/bin/sh", sroot);
	int ok = access(a, F_OK) == 0 || access(b, F_OK) == 0;
	free(a);
	free(b);
	return ok;
}

static void remove_in_source(struct source *s, char **names, int k, int check);

static int install_source(struct source *s, char **names, int n, int upgrade)
{
	const char *saved = root;
	char *sroot = sroot_of(s), **batch, *pending;
	struct fpkg *ix, *inst;
	size_t nix, ninst, count, k;
	long *plan;
	ix = read_index(s, &nix);
	if (!ix || !nix)
		die("%s: no package list, run 'bpk update %s' first", s->name, s->name);
	root = sroot;
	lock_db();
	{
		char *etc = fmt("%s/etc", sroot);
		mkdir_p(etc, 0755);
		free(etc);
	}
	inst = read_installed(&ninst);
	pending = fmt("%s/var/lib/bpk/pending", sroot);
	if (!in_base)
		run_pending(s, pending, inst, ninst);
	if (!noscripts && !in_base && !has_shell(sroot)) {
		char **base = xmalloc((nix + 1) * sizeof *base);
		int nb = 0;
		static const char *const archbase[] = { "filesystem", "coreutils", "findutils", "grep", "sed" };
		size_t j;
		for (k = 0; k < nix; k++)
			if (!strcmp(s->type, "deb") ? ix[k].f[F_EXTRA] && !strcmp(ix[k].f[F_EXTRA], "essential")
						    : offers(&ix[k], !strcmp(s->type, "apk") ? "/bin/sh" : "sh") && !is_aur(&ix[k]))
				base[nb++] = ix[k].f[F_NAME];
		for (k = 0; strcmp(s->type, "deb") && k < (size_t)nb; k++)
			if (!strcmp(base[k], "busybox-binsh"))
				base[0] = base[k];
		if (strcmp(s->type, "deb") && nb)
			nb = 1;
		for (j = 0; !strcmp(s->type, "arch") && nb && j < sizeof archbase / sizeof *archbase; j++)
			for (k = 0; k < nix; k++)
				if (!strcmp(ix[k].f[F_NAME], archbase[j]) && !is_aur(&ix[k])) {
					base[nb++] = ix[k].f[F_NAME];
					break;
				}
		for (k = 0; k < (size_t)nb && was_installed(inst, ninst, base[k]); k++)
			;
		if (k < (size_t)nb) {
			printf("%s: installing its base system first\n", s->name);
			in_base = 1;
			install_source(s, base, nb, 0);
			in_base = 0;
			free_index(inst, ninst);
			inst = read_installed(&ninst);
		}
		free(base);
	}
	if (!noscripts && !in_base && !strcmp(s->type, "apk")) {
		int have = 0;
		for (k = 0; k < ninst && !have; k++)
			have = !strcmp(inst[k].f[F_NAME], "alpine-baselayout");
		for (k = 0; !have && k < nix; k++)
			if (!strcmp(ix[k].f[F_NAME], "alpine-baselayout")) {
				char *layout[] = { "alpine-baselayout" };
				in_base = 1;
				install_source(s, layout, 1, 0);
				in_base = 0;
				free_index(inst, ninst);
				inst = read_installed(&ninst);
				break;
			}
	}
	{
		int nh;
		char **h = source_holds(s, &nh);
		plan = solve(s->type, ix, nix, inst, ninst, names, n, upgrade, h, nh, &count);
		free(h);
	}
	batch = xmalloc((count + 1) * sizeof *batch);
	for (k = 0; k < count; k++)
		batch[k] = ix[plan[k]].f[F_NAME];
	{
		char **it = xmalloc((count + 1) * sizeof *it), *title;
		size_t m;
		for (k = 0; k < count; k++) {
			const char *old = NULL;
			for (m = 0; m < ninst; m++)
				if (!strcmp(inst[m].f[F_NAME], batch[k]))
					old = inst[m].f[F_VERSION];
			it[k] = old ? fmt("%s %s -> %s", batch[k], old, ix[plan[k]].f[F_VERSION])
				    : fmt("%s %s", batch[k], ix[plan[k]].f[F_VERSION]);
		}
		title = in_base ? fmt("Base system of %s to install first", s->name) : fmt("From %s, to install or upgrade", s->name);
		if (!confirm(title, it, count))
			die("nothing was changed");
		free_words(it, count);
		free(title);
	}
	{
		const struct fpkg **aur = xmalloc((count + 1) * sizeof *aur);
		size_t na = 0;
		for (k = 0; k < count; k++)
			if (is_aur(&ix[plan[k]]))
				aur[na++] = &ix[plan[k]];
		if (na) {
			char *cache = fmt("%s/var/cache/bpk/%s/aur", main_root, s->name);
			aur_review(s, aur, na, cache);
			free(cache);
		}
		free(aur);
	}
	if (arch_hooks(s, ix, plan, inst, ninst, 0, count, 1) < 0)
		die("%s: a hook refused the transaction, nothing was installed", s->name);
	{
		size_t posted = 0;
		time_t start = time(NULL);
		struct buf pend = { 0 };
		for (k = 0; k < count; k++) {
			bput(&pend, ix[plan[k]].f[F_NAME], strlen(ix[plan[k]].f[F_NAME]));
			bput(&pend, "\n", 1);
		}
		if (pend.len && !noscripts)
			write_atomic(pending, pend.s, pend.len);
		free(pend.s);
		for (k = 0; k < count; k++) {
			const char *nm = ix[plan[k]].f[F_NAME], *old = NULL;
			size_t m;
			if (is_aur(&ix[plan[k]])) {
				post_segment(s, ix, plan, count, inst, ninst, posted, k, pending);
				posted = k;
			}
			for (m = 0; m < ninst; m++)
				if (!strcmp(inst[m].f[F_NAME], nm))
					old = inst[m].f[F_VERSION];
			install_fpkg(s, &ix[plan[k]], batch, count, old);
		}
		post_segment(s, ix, plan, count, inst, ninst, posted, count, pending);
		run_triggers(s, start);
	}
	{
		int na;
		size_t j;
		char **au = read_auto(&na);
		au = xrealloc(au, (na + count + 1) * sizeof *au);
		for (j = 0; j < nsolve_asked; j++)
			drop_auto(au, na, ix[solve_asked[j]].f[F_NAME]);
		for (k = 0; k < count; k++) {
			const char *nm = ix[plan[k]].f[F_NAME];
			size_t m;
			int asked = 0;
			for (j = 0; j < nsolve_asked && !asked; j++)
				asked = solve_asked[j] == plan[k];
			for (m = 0; m < ninst && strcmp(inst[m].f[F_NAME], nm); m++)
				;
			if (!asked && m == ninst)
				au[na++] = xstrdup(nm);
		}
		write_auto(au, na);
		free_words(au, na);
	}
	for (k = 0; k < count && !is_aur(&ix[plan[k]]); k++)
		;
	if (k < count && !keep_build && !in_base) {
		struct fpkg *now;
		size_t nnow, j;
		char *keep, **gone, **au;
		int ng = 0, na;
		now = read_installed(&nnow);
		au = read_auto(&na);
		keep = xmalloc(nnow + 1);
		gone = xmalloc((nnow + 1) * sizeof *gone);
		for (j = 0; j < nnow; j++) {
			size_t m;
			keep[j] = was_installed(inst, ninst, now[j].f[F_NAME]);
			for (m = 0; m < nsolve_asked && !keep[j]; m++)
				keep[j] = !strcmp(ix[solve_asked[m]].f[F_NAME], now[j].f[F_NAME]);
			for (m = 0; m < count && !keep[j] && strcmp(ix[plan[m]].f[F_NAME], now[j].f[F_NAME]); m++)
				;
			keep[j] |= m == count || !has_word(au, na, now[j].f[F_NAME]);
		}
		keep_needed(s->type, now, nnow, keep);
		for (j = 0; j < nnow; j++)
			if (!keep[j])
				gone[ng++] = now[j].f[F_NAME];
		if (ng) {
			printf("%s: removing what was only needed to build\n", s->name);
			remove_in_source(s, gone, ng, 2);
		}
		free_words(au, na);
		free(gone);
		free(keep);
		free_index(now, nnow);
	}
	root = saved;
	free(pending);
	free(batch);
	free(plan);
	free_index(inst, ninst);
	free_index(ix, nix);
	free(sroot);
	return count;
}

int foreign_install(char **specs, int n)
{
	int i, j;
	main_root = xstrdup(root);
	load_sources();
	for (j = 0; j < n; j++)
		if (!is_foreign_spec(specs[j]))
			die("%s: not SOURCE/NAME with a configured source", specs[j]);
	for (i = 0; i < nsources; i++) {
		char **names = xmalloc((n + 1) * sizeof *names);
		int k = 0;
		for (j = 0; j < n; j++) {
			size_t l = strlen(sources[i].name);
			if (!strncmp(specs[j], sources[i].name, l) && specs[j][l] == '/')
				names[k++] = specs[j] + l + 1;
		}
		if (k)
			install_source(&sources[i], names, k, 0);
		free(names);
	}
	refresh_shims();
	return 0;
}

int foreign_upgrade(void)
{
	int i, done = 0;
	main_root = xstrdup(root);
	load_sources();
	for (i = 0; i < nsources; i++) {
		char *sroot = sroot_of(&sources[i]);
		struct stat st;
		if (stat(sroot, &st) == 0)
			done += install_source(&sources[i], NULL, 0, 1);
		free(sroot);
	}
	refresh_shims();
	return done;
}

char *foreign_root(const char *spec, const char **name)
{
	const char *slash = strchr(spec, '/');
	char *sname, *r;
	struct source *s;
	if (!is_foreign_spec(spec))
		return NULL;
	sname = fmt("%.*s", (int)(slash - spec), spec);
	s = find_source(sname);
	free(sname);
	main_root = xstrdup(root);
	r = sroot_of(s);
	*name = slash + 1;
	return r;
}

char *foreign_pick(const char *name)
{
	const char *pin = pinned(name);
	int i;
	if (pin)
		return strcmp(pin, "bishop") ? fmt("%s/%s", pin, name) : NULL;
	for (i = 0; i < nsources; i++) {
		size_t n = 0, k;
		struct fpkg *ix = read_index(&sources[i], &n);
		char *bare = atom_name(name);
		int found;
		for (k = 0; ix && k < n && strcmp(ix[k].f[F_NAME], bare); k++)
			;
		found = ix && k < n;
		free_index(ix, n);
		free(bare);
		if (found)
			return fmt("%s/%s", sources[i].name, name);
	}
	return NULL;
}

char *foreign_installed(const char *name)
{
	int i;
	load_sources();
	if (strchr(name, '/') || name[0] == '.')
		return NULL;
	free(main_root);
	main_root = xstrdup(root);
	{
		char *spec = NULL;
		for (i = 0; i < nsources; i++) {
			char *sroot = sroot_of(&sources[i]), *mp = fmt("%s/var/lib/bpk/foreign/%s", sroot, name);
			int found = access(mp, F_OK) == 0;
			free(sroot);
			free(mp);
			if (found && spec)
				die("%s is installed from %.*s and %s, say which one (SOURCE/%s)", name,
				    (int)(strchr(spec, '/') - spec), spec, sources[i].name, name);
			if (found)
				spec = fmt("%s/%s", sources[i].name, name);
		}
		return spec;
	}
}

static void remove_in_source(struct source *s, char **names, int k, int check)
{
	const char *saved = root, *who;
	char *sroot = sroot_of(s), **au;
	struct fpkg *inst;
	size_t ninst;
	int j, na;
	root = sroot;
	inst = read_installed(&ninst);
	struct alpm *hooks = NULL;
	time_t start;
	if (check == 1 && !force && (who = still_needed(s->type, inst, ninst, names, k)))
		die("%s/%s is still needed by %s/%s (use -f to override)", s->name, names[0], s->name, who);
	if (check == 1) {
		char *title = fmt("From %s, to remove", s->name);
		if (!confirm(title, names, k))
			die("nothing was changed");
		free(title);
	}
	if (!noscripts && !strcmp(s->type, "arch")) {
		int *ops = xmalloc((k + 1) * sizeof *ops);
		for (j = 0; j < k; j++)
			ops[j] = OP_REMOVE;
		hooks = alpm_open(s, names, ops, k);
		free(ops);
		if (alpm_run(hooks, main_root, 1) < 0) {
			if (check != 2)
				die("%s: a hook refused the transaction, nothing was removed", s->name);
			warn("%s: a hook refused the removal, kept them", s->name);
			alpm_close(hooks);
			free_index(inst, ninst);
			root = saved;
			free(sroot);
			return;
		}
	}
	for (j = 0; j < k; j++) {
		char *dir = fmt("/var/lib/bpk/scripts/%s", names[j]);
		size_t m;
		for (m = 0; m < ninst && strcmp(inst[m].f[F_NAME], names[j]); m++)
			;
		if (m < ninst)
			hook(s, dir, names[j], PRE_REMOVE, NULL, inst[m].f[F_VERSION]);
		free(dir);
	}
	start = time(NULL);
	remove_packages(k, names);
	for (j = 0; j < k; j++) {
		char *dir = fmt("/var/lib/bpk/scripts/%s", names[j]);
		size_t m;
		for (m = 0; m < ninst && strcmp(inst[m].f[F_NAME], names[j]); m++)
			;
		if (m < ninst)
			hook(s, dir, names[j], POST_REMOVE, NULL, inst[m].f[F_VERSION]);
		free(dir);
	}
	au = read_auto(&na);
	for (j = 0; j < k; j++) {
		char *md = meta_dir(), *mp = fmt("%s/%s", md, names[j]), *sc = fmt("%s/var/lib/bpk/scripts/%s", root, names[j]);
		unlink(mp);
		rm_rf(sc);
		drop_auto(au, na, names[j]);
		free(md);
		free(mp);
		free(sc);
	}
	write_auto(au, na);
	free_words(au, na);
	run_triggers(s, start);
	if (hooks) {
		alpm_run(hooks, main_root, 0);
		alpm_close(hooks);
	}
	free_index(inst, ninst);
	root = saved;
	free(sroot);
}

int foreign_autoremove(int already)
{
	int i, total = 0;
	main_root = xstrdup(root);
	load_sources();
	lock_db();
	for (i = 0; i < nsources; i++) {
		const char *saved = root;
		char *sroot = sroot_of(&sources[i]), *keep, **au, **gone;
		struct fpkg *inst;
		size_t ninst, k;
		struct stat st;
		int na, ng = 0;
		if (stat(sroot, &st) < 0) {
			free(sroot);
			continue;
		}
		root = sroot;
		inst = read_installed(&ninst);
		au = read_auto(&na);
		keep = xmalloc(ninst + 1);
		for (k = 0; k < ninst; k++)
			keep[k] = !has_word(au, na, inst[k].f[F_NAME]);
		keep_needed(sources[i].type, inst, ninst, keep);
		gone = xmalloc((ninst + 1) * sizeof *gone);
		for (k = 0; k < ninst; k++)
			if (!keep[k])
				gone[ng++] = inst[k].f[F_NAME];
		root = saved;
		if (ng)
			remove_in_source(&sources[i], gone, ng, 0);
		total += ng;
		free(gone);
		free(keep);
		free_words(au, na);
		free_index(inst, ninst);
		free(sroot);
	}
	if (!total && !already)
		printf("nothing to remove\n");
	refresh_shims();
	return 0;
}

int foreign_remove(char **specs, int n)
{
	int i, j;
	main_root = xstrdup(root);
	load_sources();
	lock_db();
	for (j = 0; j < n; j++)
		if (!is_foreign_spec(specs[j]))
			die("%s: cannot remove foreign and Bishop packages in one command", specs[j]);
	for (i = 0; i < nsources; i++) {
		char **names = xmalloc((n + 1) * sizeof *names);
		size_t l = strlen(sources[i].name);
		int k = 0;
		for (j = 0; j < n; j++)
			if (!strncmp(specs[j], sources[i].name, l) && specs[j][l] == '/')
				names[k++] = specs[j] + l + 1;
		if (k)
			remove_in_source(&sources[i], names, k, 1);
		free(names);
	}
	refresh_shims();
	return 0;
}

int foreign_list(void)
{
	int i;
	const char *saved = root;
	main_root = xstrdup(root);
	load_sources();
	for (i = 0; i < nsources; i++) {
		char *sroot = sroot_of(&sources[i]);
		struct fpkg *inst;
		size_t n, k;
		root = sroot;
		inst = read_installed(&n);
		for (k = 0; k < n; k++)
			printf("%s/%s %s\n", sources[i].name, inst[k].f[F_NAME], inst[k].f[F_VERSION]);
		free_index(inst, n);
		root = saved;
		free(sroot);
	}
	return 0;
}
