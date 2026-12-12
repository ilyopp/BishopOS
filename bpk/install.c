#include <dirent.h>
#include <errno.h>
#include <hash.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "source.h"

static char *main_root;

static char *sroot_of(const struct source *s)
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
	DIR *d = opendir(dir);
	struct dirent *e;
	struct buf all = { 0 };
	*n = 0;
	if (d) {
		while ((e = readdir(d))) {
			char *path, *text;
			if (e->d_name[0] == '.')
				continue;
			path = fmt("%s/%s", dir, e->d_name);
			text = read_file(path);
			if (text)
				bput(&all, text, strlen(text));
			free(text);
			free(path);
		}
		closedir(d);
	}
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

static int untar(const char *archive, const char *dir)
{
	char *argv[] = { "tar", "-xf", (char *)archive, "-C", (char *)dir, NULL };
	mkdir_p(dir, 0755);
	return run(argv, NULL);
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

static int deb_unpack(const char *file, const char *tmp, const char *staging, const char *scripts)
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
			int bad = run(pargv, out) || untar(out, *line == 'd' ? staging : scripts);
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
	r = slen ? pgp_verify(source_keys(s), data, len, sig, slen) : -1;
	free(sig);
	free(data);
	return r;
}

static int apk_unpack(struct source *s, const struct fpkg *p, const char *file, const char *tmp, const char *staging,
		      const char *scripts)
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
	if (write_bytes(ctlpart, data + start, off[n - 2] - start) || untar(ctlpart, scripts))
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
		    !write_bytes(datapart, data + off[n - 2], len - off[n - 2]) && !untar(datapart, staging))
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

static void install_fpkg(struct source *s, const struct fpkg *fp, char **batch, int nbatch)
{
	const char *url = fp->f[F_URL], *base = strrchr(url, '/');
	char *cachedir = fmt("%s/var/cache/bpk/%s", main_root, s->name), *file, *tmp, *staging, *scripts;
	char *tmpbase = fmt("%s/var/lib/bpk/tmp", root);
	unsigned long long size = strtoull(fp->f[F_SIZE], NULL, 10);
	struct walk w;
	struct pkg *p;
	struct buf line = { 0 };
	int ok;
	if (!base || !base[1] || base[1] == '.')
		die("%s: bad package URL %s", fp->f[F_NAME], url);
	mkdir_p(cachedir, 0755);
	file = fmt("%s/%s", cachedir, base + 1);
	if (!strncmp(fp->f[F_HASH], "sha256:", 7)) {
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
		ok = !deb_unpack(file, tmp, staging, scripts);
	else if (!strcmp(s->type, "arch")) {
		if (arch_check(s, fp, file)) {
			unlink(fmt("%s/%s", cachedir, base + 1));
			rm_rf(tmp);
			die("%s: no valid signature from the keys of %s", fp->f[F_NAME], s->name);
		}
		ok = !untar(file, staging);
	}
	else
		ok = !apk_unpack(s, fp, file, tmp, staging, scripts);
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
	install_staged(staging, p, batch, nbatch);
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
		ix_add(&line, fp);
		write_atomic(mp, line.s, line.len);
		free(md);
		free(mp);
	}
	free(line.s);
	rm_rf(tmp);
	free(tmp);
	free(staging);
	free(scripts);
	free(file);
	free(cachedir);
	free(tmpbase);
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

static int install_source(struct source *s, char **names, int n, int upgrade)
{
	const char *saved = root;
	char *sroot = sroot_of(s), **batch;
	struct fpkg *ix, *inst;
	size_t nix, ninst, count, k;
	long *plan;
	ix = read_index(s, &nix);
	if (!ix || !nix)
		die("%s: no package list, run 'bpk update %s' first", s->name, s->name);
	root = sroot;
	lock_db();
	inst = read_installed(&ninst);
	{
		int nh;
		char **h = source_holds(s, &nh);
		plan = solve(s->type, ix, nix, inst, ninst, names, n, upgrade, h, nh, &count);
		free(h);
	}
	batch = xmalloc((count + 1) * sizeof *batch);
	for (k = 0; k < count; k++)
		batch[k] = ix[plan[k]].f[F_NAME];
	for (k = 0; k < count; k++)
		install_fpkg(s, &ix[plan[k]], batch, count);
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
	root = saved;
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
	if (check && !force && (who = still_needed(s->type, inst, ninst, names, k)))
		die("%s/%s is still needed by %s/%s (use -f to override)", s->name, names[0], s->name, who);
	remove_packages(k, names);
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
	free_index(inst, ninst);
	root = saved;
	free(sroot);
}

int foreign_autoremove(void)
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
	if (!total)
		printf("nothing to remove\n");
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
