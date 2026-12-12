#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "source.h"

#define AUR_LIST_MAX (256ULL << 20)
#define AUR_JSON_MAX (1ULL << 30)
#define AUR_STRING_MAX (64 << 10)
#define BUILD_ID 65530

int is_aur(const struct fpkg *p)
{
	return p->f[F_EXTRA] && !strncmp(p->f[F_EXTRA], "aur", 3) && (!p->f[F_EXTRA][3] || p->f[F_EXTRA][3] == ' ');
}

static unsigned long long jbytes;

static int jgetc(FILE *f)
{
	return ++jbytes > AUR_JSON_MAX ? EOF : getc(f);
}

static int ws(FILE *f)
{
	int c;
	while ((c = jgetc(f)) == ' ' || c == '\n' || c == '\r' || c == '\t')
		;
	return c;
}

static void utf8(struct buf *b, unsigned long u)
{
	char o[4];
	int n;
	if (u < 0x80) {
		o[0] = u;
		n = 1;
	} else if (u < 0x800) {
		o[0] = 0xc0 | u >> 6;
		o[1] = 0x80 | (u & 0x3f);
		n = 2;
	} else if (u < 0x10000) {
		o[0] = 0xe0 | u >> 12;
		o[1] = 0x80 | (u >> 6 & 0x3f);
		o[2] = 0x80 | (u & 0x3f);
		n = 3;
	} else {
		o[0] = 0xf0 | u >> 18;
		o[1] = 0x80 | (u >> 12 & 0x3f);
		o[2] = 0x80 | (u >> 6 & 0x3f);
		o[3] = 0x80 | (u & 0x3f);
		n = 4;
	}
	bput(b, o, n);
}

static long hex4(FILE *f)
{
	long u = 0;
	int i, c;
	for (i = 0; i < 4; i++) {
		c = jgetc(f);
		if (c >= '0' && c <= '9')
			u = u * 16 + c - '0';
		else if ((c | 32) >= 'a' && (c | 32) <= 'f')
			u = u * 16 + (c | 32) - 'a' + 10;
		else
			return -1;
	}
	return u;
}

static int jstring(FILE *f, struct buf *b)
{
	static const char from[] = "bfnrt", to[] = "\b\f\n\r\t";
	int c, pend = -1;
	b->len = 0;
	for (;;) {
		char ch;
		if (b->len > AUR_STRING_MAX)
			return -1;
		c = pend >= 0 ? pend : jgetc(f);
		pend = -1;
		if (c == EOF)
			return -1;
		if (c == '"' && pend < 0)
			break;
		if (c != '\\') {
			ch = c;
			bput(b, &ch, 1);
			continue;
		}
		c = jgetc(f);
		if (c == EOF)
			return -1;
		if (c == 'u') {
			long u = hex4(f), lo = -1;
			if (u < 0)
				return -1;
			if (u >= 0xd800 && u < 0xdc00) {
				int c1 = jgetc(f);
				if (c1 == '\\' && (c = jgetc(f)) == 'u') {
					lo = hex4(f);
					if (lo < 0)
						return -1;
				} else if (c1 == '\\') {
					utf8(b, 0xfffd);
					ungetc(c, f);
					jbytes--;
					pend = '\\';
					continue;
				} else {
					pend = c1;
				}
			}
			if (u >= 0xd800 && u < 0xdc00 && lo >= 0xdc00 && lo < 0xe000)
				utf8(b, 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00));
			else if (u >= 0xd800 && u < 0xe000)
				utf8(b, 0xfffd);
			else
				utf8(b, u);
			if (lo >= 0 && !(lo >= 0xdc00 && lo < 0xe000))
				utf8(b, lo >= 0xd800 && lo < 0xe000 ? 0xfffd : (unsigned long)lo);
			continue;
		}
		ch = strchr(from, c) && c ? to[strchr(from, c) - from] : c;
		bput(b, &ch, 1);
	}
	bput(b, "", 1);
	b->len--;
	return 0;
}

static int jskip(FILE *f, int c)
{
	struct buf tmp = { 0 };
	int depth = 0, r = 0;
	if (c != '"' && c != '[' && c != '{') {
		while (c != EOF && c != ',' && c != '}' && c != ']')
			c = jgetc(f);
		if (c != EOF) {
			ungetc(c, f);
			jbytes--;
		}
		return c == EOF ? -1 : 0;
	}
	do {
		if (c == '"')
			r = jstring(f, &tmp);
		else if (c == '[' || c == '{')
			depth++;
		else if (c == ']' || c == '}')
			depth--;
		else if (c == EOF)
			r = -1;
	} while (!r && depth > 0 && (c = jgetc(f)) != -2);
	free(tmp.s);
	return r;
}

static int jwords(FILE *f, struct buf *out)
{
	struct buf s = { 0 };
	int c = ws(f), r = 0;
	if (c != '[')
		return jskip(f, c) < 0 ? -1 : 1;
	while ((c = ws(f)) != ']') {
		if (c == ',')
			continue;
		if (c != '"') {
			if (jskip(f, c) < 0) {
				r = -1;
				break;
			}
			continue;
		}
		if (jstring(f, &s) < 0) {
			r = -1;
			break;
		}
		if (!s.len || strpbrk(s.s, " \t\n"))
			continue;
		if (out->len)
			bput(out, " ", 1);
		bput(out, s.s, s.len);
	}
	free(s.s);
	bput(out, "", 1);
	out->len--;
	return r;
}

static int cmpstr(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static int valid_path(const char *p)
{
	const char *pre = "/cgit/aur.git/snapshot/", *base;
	size_t l = strlen(p);
	if (strncmp(p, pre, strlen(pre)) || l < 8 || strcmp(p + l - 7, ".tar.gz") || strstr(p, ".."))
		return 0;
	base = p + strlen(pre);
	return !strchr(base, '/') && base[0] != '.' && base[0] != '-' && !strpbrk(base, " \t\\");
}

static void add_name(char ***v, size_t *n, const char *s, size_t len)
{
	*v = xrealloc(*v, (*n + 1) * sizeof **v);
	(*v)[(*n)++] = fmt("%.*s", (int)len, s);
}

static void official_names(const struct buf *ix, char ***names, size_t *n, int provides)
{
	const char *line, *end = ix->s + ix->len;
	for (line = ix->s; line && line < end;) {
		const char *nl = memchr(line, '\n', end - line), *f = line, *prov;
		int i;
		add_name(names, n, line, strcspn(line, "\t\n"));
		for (i = 0; provides && i < F_PROVIDES && f; i++)
			f = (f = memchr(f, '\t', (nl ? nl : end) - f)) ? f + 1 : NULL;
		for (prov = provides ? f : NULL; prov && prov < (nl ? nl : end) && *prov != '\t';) {
			size_t l = strcspn(prov, " \t\n=<>");
			if (l)
				add_name(names, n, prov, l);
			prov += l;
			prov += strcspn(prov, " \t\n");
			while (*prov == ' ')
				prov++;
		}
		line = nl ? nl + 1 : NULL;
	}
	qsort(*names, *n, sizeof **names, cmpstr);
}

static int known(char **names, size_t n, const char *w, size_t len)
{
	char *k = fmt("%.*s", (int)len, w);
	int r = bsearch(&k, names, n, sizeof *names, cmpstr) != NULL;
	free(k);
	return r;
}

int aur_update(const struct mirror *m, struct buf *ix, const char *tmp)
{
	char *url = fmt("%s/packages-meta-ext-v1.json.gz", m->url), *gz = fmt("%s/aur.json.gz", tmp), **names = NULL;
	char **virt = NULL;
	size_t nnames = 0, nvirt = 0, i;
	struct buf key = { 0 }, f[8], prov = { 0 };
	char *extra;
	FILE *in = NULL;
	int c, r = -1, p[2] = { -1, -1 }, st;
	pid_t pid = -1;
	memset(f, 0, sizeof f);
	jbytes = 0;
	if (fetch_max(url, gz, AUR_LIST_MAX) || pipe(p) < 0)
		goto out;
	if ((pid = fork()) == 0) {
		char *argv[] = { "gzip", "-dc", gz, NULL };
		close(p[0]);
		dup2(p[1], 1);
		close(p[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	if (pid < 0 || !(in = fdopen(p[0], "r"))) {
		close(p[0]);
		goto out;
	}
	official_names(ix, &names, &nnames, 0);
	official_names(ix, &virt, &nvirt, 1);
	if (ws(in) != '[')
		goto out;
	r = 0;
	for (;;) {
		static const char *const keys[] = { "Name", "Version", "Description", "URLPath",
						    "Depends", "MakeDepends", "Provides", "Conflicts" };
		struct fpkg pk;
		const char *w;
		int bad = 0;
		c = ws(in);
		if (c == ']')
			break;
		if (c == ',')
			continue;
		if (c != '{') {
			r = -1;
			break;
		}
		for (i = 0; i < 8; i++) {
			f[i].len = 0;
			if (f[i].s)
				f[i].s[0] = 0;
		}
		for (;;) {
			c = ws(in);
			if (c == '}')
				break;
			if (c == ',')
				continue;
			if (c != '"' || jstring(in, &key) < 0 || ws(in) != ':') {
				r = -1;
				goto out;
			}
			for (i = 0; i < 8 && strcmp(key.s, keys[i]); i++)
				;
			if (i < 4) {
				c = ws(in);
				if (c == '"' ? jstring(in, &f[i]) < 0 : jskip(in, c) < 0) {
					r = -1;
					goto out;
				}
			} else if (i < 8) {
				int k = jwords(in, &f[i]);
				if (k < 0) {
					r = -1;
					goto out;
				}
				bad |= k;
			} else if (jskip(in, ws(in)) < 0) {
				r = -1;
				goto out;
			}
		}
		if (bad || !f[0].len || !f[1].len || !f[3].len || !valid_path(f[3].s) || known(names, nnames, f[0].s, f[0].len))
			continue;
		bput(&f[4], "", 1);
		f[4].len--;
		extra = fmt(f[4].len ? "aur %s" : "aur", f[4].s);
		if (f[5].len) {
			bput(&f[4], " ", !!f[4].len);
			bput(&f[4], f[5].s, f[5].len);
		}
		bput(&f[4], f[4].len ? " base-devel" : "base-devel", f[4].len ? 11 : 10);
		bput(&f[4], "", 1);
		f[4].len--;
		prov.len = 0;
		for (w = f[6].s; w && *w;) {
			size_t l = strcspn(w, " "), nl = strcspn(w, " =<>");
			if (!known(virt, nvirt, w, nl)) {
				bput(&prov, " ", !!prov.len);
				bput(&prov, w, l);
			}
			w += l;
			w += *w == ' ';
		}
		bput(&prov, "", 1);
		prov.len--;
		memset(&pk, 0, sizeof pk);
		pk.f[F_NAME] = f[0].s;
		pk.f[F_VERSION] = f[1].s;
		pk.f[F_ARCH] = "x86_64";
		pk.f[F_DEPENDS] = f[4].s;
		pk.f[F_PROVIDES] = prov.s;
		pk.f[F_CONFLICTS] = f[7].s;
		pk.f[F_URL] = fmt("%s%s", m->url, f[3].s);
		pk.f[F_SIZE] = "0";
		pk.f[F_HASH] = "none";
		pk.f[F_DESC] = f[2].s;
		pk.f[F_EXTRA] = extra;
		ix_add(ix, &pk);
		free(pk.f[F_URL]);
		free(extra);
	}
out:
	if (in)
		fclose(in);
	if (pid > 0) {
		if (r < 0)
			kill(pid, SIGKILL);
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			r = -1;
	}
	if (jbytes > AUR_JSON_MAX)
		warn("%s: the AUR list is larger than %llu bytes", m->url, AUR_JSON_MAX);
	unlink(gz);
	for (i = 0; i < nnames; i++)
		free(names[i]);
	free(names);
	for (i = 0; i < nvirt; i++)
		free(virt[i]);
	free(virt);
	for (i = 0; i < 8; i++)
		free(f[i].s);
	free(prov.s);
	free(key.s);
	free(url);
	free(gz);
	return r;
}

static char *snap_base(const struct fpkg *p)
{
	const char *b = strrchr(p->f[F_URL], '/') + 1;
	return fmt("%.*s", (int)(strlen(b) - 7), b);
}

static void show(const char *path)
{
	struct stat st;
	char *text;
	unsigned char *c;
	if (lstat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size > (1 << 20) || !(text = read_file(path)))
		return;
	for (c = (unsigned char *)text; *c; c++)
		if ((*c < 0x20 && *c != '\n' && *c != '\t') || *c == 0x7f)
			*c = '?';
	printf("--- %s\n%s\n", strrchr(path, '/') + 1, text);
	free(text);
}

void aur_review(const struct source *s, const struct fpkg *const *list, size_t n, const char *cache)
{
	char line[16];
	size_t i;
	(void)s;
	mkdir_p(cache, 0755);
	for (i = 0; i < n; i++) {
		char *base = snap_base(list[i]), *file = fmt("%s/%s.tar.gz", cache, base), *dir = make_temp_dir(cache);
		char *top = fmt("%s/%s", dir, base), *pb = fmt("%s/PKGBUILD", top);
		char *argv[] = { "tar", "-xzf", file, "-C", dir, NULL };
		struct stat st;
		DIR *d;
		struct dirent *e;
		if (fetch_max(list[i]->f[F_URL], file, 64ULL << 20) || run(argv, NULL) || lstat(top, &st) < 0 ||
		    !S_ISDIR(st.st_mode) || lstat(pb, &st) < 0 || !S_ISREG(st.st_mode))
			die("%s: cannot get its build recipe from %s", list[i]->f[F_NAME], list[i]->f[F_URL]);
		printf("==> %s %s from the AUR: anyone can publish there, read what it runs\n", list[i]->f[F_NAME],
		       list[i]->f[F_VERSION]);
		show(pb);
		if ((d = opendir(top))) {
			while ((e = readdir(d))) {
				size_t l = strlen(e->d_name);
				if (l > 8 && !strcmp(e->d_name + l - 8, ".install")) {
					char *x = fmt("%s/%s", top, e->d_name);
					show(x);
					free(x);
				}
			}
			closedir(d);
		}
		rm_rf(dir);
		free(dir);
		free(top);
		free(pb);
		free(file);
		free(base);
	}
	if (assume_yes || !n)
		return;
	if (!isatty(0))
		die("AUR packages are built only after review: read the recipes above, then add -y");
	printf("Build and install %zu AUR package%s? [y/N] ", n, n > 1 ? "s" : "");
	fflush(stdout);
	if (!fgets(line, sizeof line, stdin) || (line[0] != 'y' && line[0] != 'Y'))
		die("nothing was installed");
}

static int built_name(const char *file, const char *name)
{
	size_t l = strlen(name);
	const char *rest = file + l + 1, *ext = strstr(file, ".pkg.tar"), *d1, *d2;
	if (strncmp(file, name, l) || file[l] != '-' || !ext || ext < rest)
		return 0;
	d1 = memchr(rest, '-', ext - rest);
	d2 = d1 ? memchr(d1 + 1, '-', ext - d1 - 1) : NULL;
	return d1 && d2 && !memchr(d2 + 1, '-', ext - d2 - 1) && d2 != d1 + 1 && d1 != rest;
}

static void kill_builds(void)
{
	pid_t pid = fork();
	int st;
	if (pid == 0) {
		if (setgroups(0, NULL) < 0 || setgid(BUILD_ID) < 0 || setuid(BUILD_ID) < 0)
			_exit(1);
		kill(-1, SIGKILL);
		_exit(0);
	}
	while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
}

static int real_dir(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

char *aur_build(const struct source *s, const struct fpkg *p, const char *cache, const char *sysroot)
{
	char *base = snap_base(p), *bdir = fmt("%s/var/lib/bpk/build", root), *work = fmt("%s/%s", bdir, base);
	char *out = fmt("%s/out", work), *snap = fmt("%s/%s.tar.gz", work, base);
	char *cached = fmt("%s/%s.tar.gz", cache, base), *found = NULL, *vout = fmt("/var/lib/bpk/build/%s/out", base);
	char *vwork = fmt("/var/lib/bpk/build/%s", base);
	DIR *d;
	struct dirent *e;
	pid_t pid;
	int st, priv = geteuid() == 0;
	if (priv)
		kill_builds();
	mkdir_p(bdir, 0755);
	if (!real_dir(bdir) || (priv && (chown(bdir, 0, 0) < 0 || chmod(bdir, 0755) < 0)))
		die("%s: %s is not a directory of root", p->f[F_NAME], bdir);
	rm_rf(work);
	if (mkdir(work, 0755) < 0 || mkdir(out, 0755) < 0)
		die("%s: cannot prepare %s: %s", p->f[F_NAME], work, strerror(errno));
	copy_file(cached, snap);
	if (priv && (chown(snap, BUILD_ID, BUILD_ID) < 0 || chown(out, BUILD_ID, BUILD_ID) < 0 ||
		     chown(work, BUILD_ID, BUILD_ID) < 0))
		die("%s: %s", work, strerror(errno));
	printf("building %s %s\n", p->f[F_NAME], p->f[F_VERSION]);
	fflush(NULL);
	pid = fork();
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (!pid) {
		static const char *script = "for t in bsdtar tar /run/host/bin/tar; do command -v $t > /dev/null && break; done; "
					    "cd \"$1\" && $t -xzf \"$2.tar.gz\" && cd \"$2\" && "
					    "exec makepkg --nodeps --nocheck --skippgpcheck --noconfirm --noprogressbar";
		char *argv[] = { "sh", "-c", (char *)script, "sh", vwork, base, NULL };
		int fd;
		setsid();
		if ((fd = open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0) {
			dup2(fd, 0);
			close(fd);
		}
		for (fd = 3; fd < 1024; fd++)
			close(fd);
		root = sysroot;
		enter_view(s);
		if (priv && (setgroups(0, NULL) < 0 || setgid(BUILD_ID) < 0 || setuid(BUILD_ID) < 0 || setuid(0) == 0))
			_exit(126);
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0)
			_exit(126);
		setenv("HOME", vwork, 1);
		setenv("PKGDEST", vout, 1);
		unsetenv("SRCDEST");
		unsetenv("BUILDDIR");
		execvp("sh", argv);
		_exit(127);
	}
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR)
			die("waitpid: %s", strerror(errno));
	if (priv)
		kill_builds();
	if (WIFEXITED(st) && !WEXITSTATUS(st) && real_dir(work) && real_dir(out) && (d = opendir(out))) {
		while (!found && (e = readdir(d))) {
			char *f = fmt("%s/%s", out, e->d_name);
			struct stat fs;
			if (built_name(e->d_name, p->f[F_NAME]) && lstat(f, &fs) == 0 && S_ISREG(fs.st_mode) &&
			    (unsigned long long)fs.st_size <= FETCH_MAX) {
				found = fmt("%s/%s", cache, e->d_name);
				copy_file(f, found);
			}
			free(f);
		}
		closedir(d);
	}
	rm_rf(work);
	if (!WIFEXITED(st) || WEXITSTATUS(st))
		die("%s: the build failed%s", p->f[F_NAME],
		    WIFEXITED(st) && WEXITSTATUS(st) == 127 ? " (is makepkg installed in this source?)" : "");
	if (!found)
		die("%s: the build made no package of that name", p->f[F_NAME]);
	free(base);
	free(bdir);
	free(work);
	free(out);
	free(snap);
	free(cached);
	free(vout);
	free(vwork);
	return found;
}
