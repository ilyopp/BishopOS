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

struct unpacked {
	char *tmp, *root, *scripts, *owners;
};

static int as_signed(const struct fpkg *fp, const char *file)
{
	unsigned long long size = is_aur(fp) ? 0 : strtoull(fp->f[F_SIZE], NULL, 10);
	struct stat st;
	char hex[65];
	if (stat(file, &st) < 0 || (size && (unsigned long long)st.st_size != size))
		return 0;
	return strncmp(fp->f[F_HASH], "sha256:", 7) || (hash_file(file, hex) == 0 && !strcmp(hex, fp->f[F_HASH] + 7));
}

static void download(const struct fpkg *fp, const char *file)
{
	unsigned long long size = strtoull(fp->f[F_SIZE], NULL, 10);
	if (!strncmp(fp->f[F_HASH], "sha256:", 7)) {
		if (!as_signed(fp, file) && fetch_checked(fp->f[F_URL], file, size, fp->f[F_HASH] + 7))
			die("%s: download failed", fp->f[F_NAME]);
	} else if (fetch_max(fp->f[F_URL], file, size ? size : FETCH_MAX)) {
		die("%s: download failed", fp->f[F_URL]);
	}
}

static void unpack(struct source *s, const struct fpkg *fp, const char *file, const char *cached, struct unpacked *u)
{
	char *tmpbase = fmt("%s/var/lib/bpk/tmp", root), *copy;
	int failed;
	u->tmp = make_temp_dir(tmpbase);
	u->root = fmt("%s/root", u->tmp);
	u->scripts = fmt("%s/scripts", u->tmp);
	u->owners = fmt("%s/owners", u->tmp);
	mkdir_p(u->root, 0755);
	mkdir_p(u->scripts, 0755);
	copy = fmt("%s/pkg", u->tmp);
	copy_file(file, copy);
	if (!as_signed(fp, copy)) {
		rm_rf(u->tmp);
		unlink(file);
		die("%s: the package does not match its signed index", fp->f[F_NAME]);
	}
	if (!strcmp(s->type, "arch") && !is_aur(fp) && arch_check(s, fp, copy)) {
		unlink(cached);
		rm_rf(u->tmp);
		die("%s: no valid signature from the keys of %s", fp->f[F_NAME], mirror_keys_for(s, fp->f[F_URL]));
	}
	if (!strcmp(s->type, "deb"))
		failed = deb_unpack(copy, u->tmp, u->root, u->scripts, u->owners);
	else if (!strcmp(s->type, "arch"))
		failed = untar(copy, u->root, u->owners);
	else
		failed = apk_unpack(s, fp, copy, u->tmp, u->root, u->scripts, u->owners);
	if (failed) {
		unlink(cached);
		rm_rf(u->tmp);
		die("%s: the package does not match its signed index or cannot be unpacked", fp->f[F_NAME]);
	}
	if (!strcmp(s->type, "arch"))
		move_control(u->root, u->scripts);
	free(copy);
	free(tmpbase);
}

static struct pkg *unpacked_pkg(const struct fpkg *fp, const char *tree)
{
	struct walk w = { 0 };
	struct pkg *p = calloc(1, sizeof *p);
	if (!p)
		die("out of memory");
	p->name = xstrdup(fp->f[F_NAME]);
	split_version(fp->f[F_VERSION], &p->version, &p->release);
	p->desc = xstrdup(fp->f[F_DESC]);
	w.p = p;
	w.base = tree;
	walk_tree(&w, "");
	p->size = w.size;
	return p;
}

static void drop_placeholders(const char *tree)
{
	static const char *const names[] = { "passwd", "group", "resolv.conf", "hosts", "hostname", "localtime" };
	size_t i;
	for (i = 0; i < sizeof names / sizeof *names; i++) {
		char *new = fmt("%s/etc/%s", tree, names[i]), *old = fmt("%s/etc/%s", root, names[i]);
		struct stat st;
		if (lstat(new, &st) == 0 && lstat(old, &st) == 0 && S_ISREG(st.st_mode) && !st.st_size)
			unlink(old);
		free(new);
		free(old);
	}
}

static void keep_scripts(const char *scripts, const char *name)
{
	char *dir = fmt("%s/var/lib/bpk/scripts", root), *to = fmt("%s/%s", dir, name);
	mkdir_p(dir, 0755);
	rm_rf(to);
	if (rename(scripts, to) < 0)
		die("%s: %s", to, strerror(errno));
	free(to);
	free(dir);
}

static void record(const struct fpkg *fp)
{
	char *dir = meta_dir(), *path = fmt("%s/%s", dir, fp->f[F_NAME]);
	struct fpkg kept = *fp;
	struct buf line = { 0 };
	if (is_aur(fp) && fp->f[F_EXTRA][3]) {
		kept.f[F_DEPENDS] = fp->f[F_EXTRA] + 4;
		kept.f[F_EXTRA] = "aur";
	}
	mkdir_p(dir, 0755);
	ix_add(&line, &kept);
	write_atomic(path, line.s, line.len);
	free(line.s);
	free(path);
	free(dir);
}

static void install_fpkg(struct source *s, const struct fpkg *fp, char **batch, int nbatch, const char *old)
{
	const char *name = fp->f[F_NAME], *base = strrchr(fp->f[F_URL], '/');
	char *cache = fmt("%s/var/cache/bpk/%s", main_root, s->name), *cached, *file, *scripts;
	struct unpacked u;
	if (!base || !base[1] || base[1] == '.')
		die("%s: bad package URL %s", name, fp->f[F_URL]);
	mkdir_p(cache, 0755);
	cached = fmt("%s/%s", cache, base + 1);
	if (is_aur(fp)) {
		char *dir = fmt("%s/aur", cache);
		file = aur_build(s, fp, dir, main_root);
		free(dir);
	} else {
		file = xstrdup(cached);
		download(fp, file);
	}
	unpack(s, fp, file, cached, &u);
	drop_placeholders(u.root);
	scripts = view_path(u.scripts);
	hook(s, scripts, name, old ? PRE_UPGRADE : PRE_INSTALL, fp->f[F_VERSION], old);
	install_staged(u.root, unpacked_pkg(fp, u.root), batch, nbatch);
	give_owners(u.owners);
	keep_scripts(u.scripts, name);
	record(fp);
	rm_rf(u.tmp);
	if (is_aur(fp))
		unlink(file);
	free(scripts);
	free(u.tmp);
	free(u.root);
	free(u.scripts);
	free(u.owners);
	free(file);
	free(cached);
	free(cache);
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

static const char *version_in(const struct fpkg *list, size_t n, const char *name)
{
	size_t i;
	for (i = 0; i < n; i++)
		if (!strcmp(list[i].f[F_NAME], name))
			return list[i].f[F_VERSION];
	return NULL;
}

struct transaction {
	struct source *s;
	struct fpkg *ix, *inst;
	size_t nix, ninst, count;
	long *plan;
	char **names, *pending;
};

static const struct fpkg *planned(const struct transaction *t, size_t k)
{
	return &t->ix[t->plan[k]];
}

static const char *old_version(const struct transaction *t, const char *name)
{
	return version_in(t->inst, t->ninst, name);
}

static void write_pending(const struct transaction *t, size_t from)
{
	struct buf rest = { 0 };
	for (; from < t->count; from++) {
		bput(&rest, t->names[from], strlen(t->names[from]));
		bput(&rest, "\n", 1);
	}
	if (rest.len && !noscripts)
		write_atomic(t->pending, rest.s, rest.len);
	else
		unlink(t->pending);
	free(rest.s);
}

static void post_range(const struct transaction *t, size_t from, size_t to)
{
	for (; from < to; from++) {
		const char *name = t->names[from], *old = old_version(t, name);
		char *dir = fmt("/var/lib/bpk/scripts/%s", name);
		hook(t->s, dir, name, old ? POST_UPGRADE : POST_INSTALL, planned(t, from)->f[F_VERSION], old);
		free(dir);
	}
}

static int arch_hooks(const struct transaction *t, size_t from, size_t to, int pre)
{
	size_t k, n = to - from;
	struct alpm *a;
	int *ops, r;
	if (noscripts || strcmp(t->s->type, "arch") || to <= from)
		return 0;
	ops = xmalloc(n * sizeof *ops);
	for (k = 0; k < n; k++)
		ops[k] = old_version(t, t->names[from + k]) ? OP_UPGRADE : OP_INSTALL;
	a = alpm_open(t->s, t->names + from, ops, n);
	r = alpm_run(a, main_root, pre);
	alpm_close(a);
	free(ops);
	return r;
}

static void post_segment(const struct transaction *t, size_t from, size_t to)
{
	post_range(t, from, to);
	arch_hooks(t, from, to, 0);
	write_pending(t, to);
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

static int install_source(struct source *s, char **names, int n, int upgrade);

static void install_base(struct transaction *t, char **names, int n)
{
	in_base = 1;
	install_source(t->s, names, n, 0);
	in_base = 0;
	free_index(t->inst, t->ninst);
	t->inst = read_installed(&t->ninst);
}

static int add_named(const struct transaction *t, char **to, int n, const char *name)
{
	size_t k;
	for (k = 0; k < t->nix; k++)
		if (!strcmp(t->ix[k].f[F_NAME], name) && !is_aur(&t->ix[k])) {
			to[n++] = t->ix[k].f[F_NAME];
			break;
		}
	return n;
}

static int essential_packages(const struct transaction *t, char **to)
{
	size_t k;
	int n = 0;
	for (k = 0; k < t->nix; k++)
		if (t->ix[k].f[F_EXTRA] && !strcmp(t->ix[k].f[F_EXTRA], "essential"))
			to[n++] = t->ix[k].f[F_NAME];
	return n;
}

static int shell_package(const struct transaction *t, char **to)
{
	const char *sh = !strcmp(t->s->type, "apk") ? "/bin/sh" : "sh";
	size_t k;
	int n = 0;
	for (k = 0; k < t->nix; k++) {
		char *name = t->ix[k].f[F_NAME];
		if (!offers(&t->ix[k], sh) || is_aur(&t->ix[k]))
			continue;
		if (!n || !strcmp(name, "busybox-binsh"))
			to[0] = name;
		n = 1;
	}
	return n;
}

static void need_base_system(struct transaction *t, const char *sroot)
{
	static const char *const arch[] = { "filesystem", "coreutils", "findutils", "grep", "sed" };
	char **base;
	size_t i;
	int n, k;
	if (has_shell(sroot))
		return;
	base = xmalloc((t->nix + sizeof arch / sizeof *arch) * sizeof *base);
	n = !strcmp(t->s->type, "deb") ? essential_packages(t, base) : shell_package(t, base);
	for (i = 0; n && !strcmp(t->s->type, "arch") && i < sizeof arch / sizeof *arch; i++)
		n = add_named(t, base, n, arch[i]);
	for (k = 0; k < n && old_version(t, base[k]); k++)
		;
	if (k < n) {
		printf("%s: installing its base system first\n", t->s->name);
		install_base(t, base, n);
	}
	free(base);
}

static void need_alpine_layout(struct transaction *t)
{
	char *layout[] = { "alpine-baselayout" };
	if (!strcmp(t->s->type, "apk") && !old_version(t, layout[0]) && version_in(t->ix, t->nix, layout[0]))
		install_base(t, layout, 1);
}

static void make_plan(struct transaction *t, char **names, int n, int upgrade)
{
	int nheld;
	char **held_names = source_holds(t->s, &nheld);
	size_t k;
	t->plan = solve(t->s->type, t->ix, t->nix, t->inst, t->ninst, names, n, upgrade, held_names, nheld, &t->count);
	free(held_names);
	t->names = xmalloc((t->count + 1) * sizeof *t->names);
	for (k = 0; k < t->count; k++)
		t->names[k] = planned(t, k)->f[F_NAME];
}

static void confirm_plan(const struct transaction *t)
{
	char **lines = xmalloc((t->count + 1) * sizeof *lines);
	char *title = in_base ? fmt("Base system of %s to install first", t->s->name)
			      : fmt("From %s, to install or upgrade", t->s->name);
	size_t k;
	for (k = 0; k < t->count; k++) {
		const char *old = old_version(t, t->names[k]), *new = planned(t, k)->f[F_VERSION];
		lines[k] = old ? fmt("%s %s -> %s", t->names[k], old, new) : fmt("%s %s", t->names[k], new);
	}
	if (!confirm(title, lines, t->count))
		die("nothing was changed");
	free_words(lines, t->count);
	free(title);
}

static size_t review_aur(const struct transaction *t)
{
	const struct fpkg **aur = xmalloc((t->count + 1) * sizeof *aur);
	size_t k, n = 0;
	for (k = 0; k < t->count; k++)
		if (is_aur(planned(t, k)))
			aur[n++] = planned(t, k);
	if (n) {
		char *cache = fmt("%s/var/cache/bpk/%s/aur", main_root, t->s->name);
		aur_review(t->s, aur, n, cache);
		free(cache);
	}
	free(aur);
	return n;
}

static void install_plan(const struct transaction *t)
{
	time_t start = time(NULL);
	size_t posted = 0, k;
	if (t->count && !noscripts)
		write_pending(t, 0);
	for (k = 0; k < t->count; k++) {
		if (is_aur(planned(t, k))) {
			post_segment(t, posted, k);
			posted = k;
		}
		install_fpkg(t->s, planned(t, k), t->names, t->count, old_version(t, t->names[k]));
	}
	post_segment(t, posted, t->count);
	run_triggers(t->s, start);
}

static int was_asked(const struct transaction *t, const char *name)
{
	size_t k;
	for (k = 0; k < nsolve_asked; k++)
		if (!strcmp(t->ix[solve_asked[k]].f[F_NAME], name))
			return 1;
	return 0;
}

static void mark_auto(const struct transaction *t)
{
	size_t k;
	int n;
	char **list = read_auto(&n);
	list = xrealloc(list, (n + t->count + 1) * sizeof *list);
	for (k = 0; k < nsolve_asked; k++)
		drop_auto(list, n, t->ix[solve_asked[k]].f[F_NAME]);
	for (k = 0; k < t->count; k++)
		if (!was_asked(t, t->names[k]) && !old_version(t, t->names[k]))
			list[n++] = xstrdup(t->names[k]);
	write_auto(list, n);
	free_words(list, n);
}

static void remove_build_tools(const struct transaction *t)
{
	size_t n, k;
	struct fpkg *now = read_installed(&n);
	int nautos, ngone = 0;
	char **autos = read_auto(&nautos), **gone = xmalloc((n + 1) * sizeof *gone), *keep = xmalloc(n + 1);
	for (k = 0; k < n; k++) {
		char *name = now[k].f[F_NAME];
		keep[k] = old_version(t, name) || was_asked(t, name) || !has_word(t->names, t->count, name) ||
			  !has_word(autos, nautos, name);
	}
	keep_needed(t->s->type, now, n, keep);
	for (k = 0; k < n; k++)
		if (!keep[k])
			gone[ngone++] = now[k].f[F_NAME];
	if (ngone) {
		printf("%s: removing what was only needed to build\n", t->s->name);
		remove_in_source(t->s, gone, ngone, 2);
	}
	free_words(autos, nautos);
	free(gone);
	free(keep);
	free_index(now, n);
}

static int install_source(struct source *s, char **names, int n, int upgrade)
{
	const char *saved = root;
	char *sroot = sroot_of(s), *etc = fmt("%s/etc", sroot);
	struct transaction t = { 0 };
	size_t from_aur;
	t.s = s;
	t.ix = read_index(s, &t.nix);
	if (!t.ix || !t.nix)
		die("%s: no package list, run 'bpk update %s' first", s->name, s->name);
	root = sroot;
	lock_db();
	mkdir_p(etc, 0755);
	t.inst = read_installed(&t.ninst);
	t.pending = fmt("%s/var/lib/bpk/pending", sroot);
	if (!in_base)
		run_pending(s, t.pending, t.inst, t.ninst);
	if (!in_base && !noscripts) {
		need_base_system(&t, sroot);
		need_alpine_layout(&t);
	}
	make_plan(&t, names, n, upgrade);
	confirm_plan(&t);
	from_aur = review_aur(&t);
	if (arch_hooks(&t, 0, t.count, 1) < 0)
		die("%s: a hook refused the transaction, nothing was installed", s->name);
	install_plan(&t);
	mark_auto(&t);
	if (from_aur && !keep_build && !in_base)
		remove_build_tools(&t);
	root = saved;
	free(t.pending);
	free(t.names);
	free(t.plan);
	free_index(t.inst, t.ninst);
	free_index(t.ix, t.nix);
	free(etc);
	free(sroot);
	return t.count;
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
