#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sha256.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include "source.h"

const char *root = "";
int force, verbose, nodeps, noscripts, assume_yes, keep_build;
static int recovering;
static unsigned tmp_counter;

void die(const char *fmt, ...)
{
	va_list ap;
	char msg[1024];
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	fflush(stdout);
	dprintf(2, "bpk: %s\n", msg);
	if (recovering)
		dprintf(2, "bpk: an interrupted operation could not be completed; fix the cause and run bpk again, "
			   "or delete %s/" DB_DIR "/journal to abandon it\n", root);
	exit(1);
}

void warn(const char *fmt, ...)
{
	va_list ap;
	char msg[1024];
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	fflush(stdout);
	dprintf(2, "bpk: %s\n", msg);
}

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		die("out of memory");
	return p;
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p)
		die("out of memory");
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

char *fmt(const char *f, ...)
{
	va_list ap;
	int n;
	char *s;
	va_start(ap, f);
	n = vsnprintf(NULL, 0, f, ap);
	va_end(ap);
	s = xmalloc(n + 1);
	va_start(ap, f);
	vsnprintf(s, n + 1, f, ap);
	va_end(ap);
	return s;
}

void bput(struct buf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

void bprintf(struct buf *b, const char *f, ...)
{
	va_list ap;
	char small[512];
	int n;
	va_start(ap, f);
	n = vsnprintf(small, sizeof small, f, ap);
	va_end(ap);
	if ((size_t)n < sizeof small) {
		bput(b, small, n);
		return;
	}
	{
		char *big = xmalloc(n + 1);
		va_start(ap, f);
		vsnprintf(big, n + 1, f, ap);
		va_end(ap);
		bput(b, big, n);
		free(big);
	}
}

char *rp(const char *rel)
{
	return fmt("%s/%s", root, rel);
}

char *read_file(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct buf b = { 0 };
	char tmp[65536];
	ssize_t n;
	if (fd < 0)
		return NULL;
	bput(&b, "", 0);
	while ((n = read(fd, tmp, sizeof tmp)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			free(b.s);
			return NULL;
		}
		bput(&b, tmp, n);
	}
	close(fd);
	return b.s;
}

static void fsync_dir(const char *path)
{
	char *d = xstrdup(path), *slash = strrchr(d, '/');
	int fd;
	if (slash)
		*(slash == d ? slash + 1 : slash) = 0;
	else
		strcpy(d, ".");
	fd = open(d, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
	free(d);
}

void write_atomic(const char *path, const char *data, size_t len)
{
	const char *base = strrchr(path, '/');
	char *tmp = base ? fmt("%.*s/.%s.tmp", (int)(base - path), path, base + 1) : fmt(".%s.tmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
	size_t off = 0;
	if (fd < 0)
		die("%s: %s", tmp, strerror(errno));
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			die("%s: %s", tmp, strerror(errno));
		off += w;
	}
	if (fsync(fd) < 0 || close(fd) < 0)
		die("%s: %s", tmp, strerror(errno));
	if (rename(tmp, path) < 0)
		die("%s: %s", path, strerror(errno));
	fsync_dir(path);
	free(tmp);
}

void mkdir_p(const char *path, unsigned mode)
{
	char *p = xstrdup(path), *s;
	for (s = p + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(p, 0755) < 0 && errno != EEXIST)
			die("%s: %s", p, strerror(errno));
		*s = '/';
	}
	if (mkdir(p, mode) < 0 && errno != EEXIST)
		die("%s: %s", p, strerror(errno));
	free(p);
}

void rm_rf(const char *path)
{
	struct stat st;
	if (lstat(path, &st) < 0)
		return;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *e;
		if (d) {
			while ((e = readdir(d))) {
				char *c;
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				c = fmt("%s/%s", path, e->d_name);
				rm_rf(c);
				free(c);
			}
			closedir(d);
		}
		rmdir(path);
	} else {
		unlink(path);
	}
}

char *make_temp_dir(const char *base)
{
	for (;;) {
		char *p = fmt("%s/%d.%u.%ld", base, (int)getpid(), tmp_counter++, (long)time(NULL));
		if (mkdir(p, 0700) == 0)
			return p;
		if (errno != EEXIST)
			die("%s: %s", p, strerror(errno));
		free(p);
	}
}

int run(char *const argv[], const char *out_path)
{
	pid_t pid = fork();
	int st;
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (!pid) {
		if (out_path) {
			int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
			if (fd < 0 || dup2(fd, 1) < 0)
				_exit(127);
		}
		execvp(argv[0], argv);
		dprintf(2, "bpk: %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR)
			die("waitpid: %s", strerror(errno));
	if (WIFEXITED(st))
		return WEXITSTATUS(st);
	return 128 + WTERMSIG(st);
}

int hash_file(const char *path, char hex[65])
{
	static unsigned char buf[1 << 16];
	struct sha256 s;
	unsigned char d[32];
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	ssize_t n;
	if (fd < 0)
		return -1;
	sha256_init(&s);
	while ((n = read(fd, buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		sha256_update(&s, buf, n);
	}
	close(fd);
	sha256_final(&s, d);
	sha256_hex(d, hex);
	return 0;
}

char **split_words(const char *s, int *n)
{
	char **v = NULL;
	*n = 0;
	while (s && *s) {
		const char *e;
		while (*s == ' ' || *s == '\t')
			s++;
		if (!*s)
			break;
		for (e = s; *e && *e != ' ' && *e != '\t'; e++)
			;
		v = xrealloc(v, (*n + 2) * sizeof *v);
		v[*n] = xmalloc(e - s + 1);
		memcpy(v[*n], s, e - s);
		v[*n][e - s] = 0;
		(*n)++;
		s = e;
	}
	if (v)
		v[*n] = NULL;
	return v;
}

static int valid_name(const char *s)
{
	if (!s || !*s || !((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9')))
		return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || strchr("+_.-", *s)))
			return 0;
	return 1;
}

static int valid_version(const char *s)
{
	if (!s || !*s)
		return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("+_.~", *s)))
			return 0;
	return 1;
}

static int valid_release(const char *s)
{
	if (!s || !*s)
		return 0;
	for (; *s; s++)
		if (*s < '0' || *s > '9')
			return 0;
	return 1;
}

int has_word(char **v, int n, const char *w)
{
	int i;
	for (i = 0; i < n; i++)
		if (v[i] && !strcmp(v[i], w))
			return 1;
	return 0;
}

static void parse_info_line(struct pkg *p, const char *key, const char *val)
{
	if (!strcmp(key, "name"))
		p->name = xstrdup(val);
	else if (!strcmp(key, "version"))
		p->version = xstrdup(val);
	else if (!strcmp(key, "release"))
		p->release = xstrdup(val);
	else if (!strcmp(key, "desc"))
		p->desc = xstrdup(val);
	else if (!strcmp(key, "depends"))
		p->depends = split_words(val, &p->ndepends);
	else if (!strcmp(key, "makedepends"))
		p->makedepends = split_words(val, &p->nmakedepends);
	else if (!strcmp(key, "backup"))
		p->backup = split_words(val, &p->nbackup);
	else if (!strcmp(key, "size"))
		p->size = strtoull(val, NULL, 10);
}

static int parse_manifest_line(struct pkg *p, char *line)
{
	char *f[4], *s = line;
	int i;
	struct entry *e;
	for (i = 0; i < 3; i++) {
		char *t = strchr(s, '\t');
		if (!t)
			return -1;
		*t = 0;
		f[i] = s;
		s = t + 1;
	}
	f[3] = s;
	if (strlen(f[0]) != 1 || !strchr("fdl", f[0][0]) || !*f[3])
		return -1;
	p->ent = xrealloc(p->ent, (p->nent + 1) * sizeof *p->ent);
	e = &p->ent[p->nent++];
	e->type = f[0][0];
	e->mode = strtoul(f[1], NULL, 8) & 07777;
	e->data = xstrdup(f[2]);
	e->path = xstrdup(f[3]);
	return 0;
}

static struct pkg *parse_pkg(char *text, int has_manifest_section, char *manifest)
{
	struct pkg *p = calloc(1, sizeof *p);
	char *line = text, *next;
	int in_manifest = 0;
	if (!p)
		die("out of memory");
	for (; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (!*line)
			continue;
		if (has_manifest_section && !strcmp(line, "%manifest")) {
			in_manifest = 1;
			continue;
		}
		if (in_manifest) {
			if (parse_manifest_line(p, line) < 0)
				die("corrupt manifest line: %s", line);
			continue;
		}
		{
			char *eq = strstr(line, " = ");
			if (eq) {
				*eq = 0;
				parse_info_line(p, line, eq + 3);
			}
		}
	}
	for (line = manifest; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (*line && parse_manifest_line(p, line) < 0)
			die("corrupt manifest line: %s", line);
	}
	if (!p->release)
		p->release = xstrdup("1");
	if (!p->desc)
		p->desc = xstrdup("");
	return p;
}

void free_words(char **v, int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

void free_pkg(struct pkg *p)
{
	size_t i;
	if (!p)
		return;
	free(p->name);
	free(p->version);
	free(p->release);
	free(p->desc);
	free_words(p->depends, p->ndepends);
	free_words(p->makedepends, p->nmakedepends);
	free_words(p->backup, p->nbackup);
	for (i = 0; i < p->nent; i++) {
		free(p->ent[i].data);
		free(p->ent[i].path);
	}
	free(p->ent);
	free(p);
}

static char *db_path(const char *name)
{
	return fmt("%s/" DB_DIR "/installed/%s", root, name);
}

struct pkg *db_load(const char *name)
{
	char *path, *text;
	struct pkg *p;
	if (!valid_name(name))
		return NULL;
	path = db_path(name);
	text = read_file(path);
	free(path);
	if (!text)
		return NULL;
	p = parse_pkg(text, 1, NULL);
	free(text);
	if (!p->name || strcmp(p->name, name))
		die("database entry for %s is corrupt", name);
	return p;
}

static int name_cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

char **dir_names(const char *dir, int *n)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char **v;
	*n = 0;
	if (!d)
		return NULL;
	v = xrealloc(NULL, sizeof *v);
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		v = xrealloc(v, (*n + 2) * sizeof *v);
		v[(*n)++] = xstrdup(e->d_name);
	}
	closedir(d);
	qsort(v, *n, sizeof *v, name_cmp);
	v[*n] = NULL;
	return v;
}

static char **db_names(int *n)
{
	char *dir = fmt("%s/" DB_DIR "/installed", root), **v = dir_names(dir, n);
	free(dir);
	return v;
}

static void info_text(struct buf *b, const struct pkg *p)
{
	int i;
	bprintf(b, "name = %s\nversion = %s\nrelease = %s\ndesc = %s\n", p->name, p->version, p->release, p->desc);
	bprintf(b, "depends =");
	for (i = 0; i < p->ndepends; i++)
		bprintf(b, " %s", p->depends[i]);
	bprintf(b, "\nmakedepends =");
	for (i = 0; i < p->nmakedepends; i++)
		bprintf(b, " %s", p->makedepends[i]);
	bprintf(b, "\nbackup =");
	for (i = 0; i < p->nbackup; i++)
		bprintf(b, " %s", p->backup[i]);
	bprintf(b, "\nsize = %llu\n", p->size);
}

static void manifest_text(struct buf *b, const struct pkg *p)
{
	size_t i;
	for (i = 0; i < p->nent; i++)
		bprintf(b, "%c\t%04o\t%s\t%s\n", p->ent[i].type, p->ent[i].mode, p->ent[i].data, p->ent[i].path);
}

static void db_write(const struct pkg *p)
{
	struct buf b = { 0 };
	char *path = db_path(p->name);
	info_text(&b, p);
	bprintf(&b, "%%manifest\n");
	manifest_text(&b, p);
	write_atomic(path, b.s, b.len);
	free(path);
	free(b.s);
}

static char *journal_path(void)
{
	return fmt("%s/" DB_DIR "/journal", root);
}

static void journal_set(const char *text)
{
	char *j = journal_path();
	write_atomic(j, text, strlen(text));
	free(j);
}

static void journal_clear(void)
{
	char *j = journal_path();
	sync();
	unlink(j);
	fsync_dir(j);
	free(j);
}

void setup_db(void)
{
	char *d = fmt("%s/" DB_DIR "/installed", root);
	char *t = fmt("%s/" DB_DIR "/tmp", root);
	mkdir_p(d, 0755);
	mkdir_p(t, 0700);
	free(d);
	free(t);
}

static int is_backup(const struct pkg *p, const char *path)
{
	return p && has_word(p->backup, p->nbackup, path);
}

static int same_content(const char *a, const char *b)
{
	char x[8192], y[8192];
	int fa = open(a, O_RDONLY | O_NOFOLLOW | O_CLOEXEC), fb = open(b, O_RDONLY | O_NOFOLLOW | O_CLOEXEC), same = fa >= 0 && fb >= 0;
	while (same) {
		ssize_t n = read(fa, x, sizeof x), m = n > 0 ? read(fb, y, n) : read(fb, y, 1);
		if (n < 0 || m != (n > 0 ? n : 0) || (n > 0 && memcmp(x, y, n)))
			same = 0;
		if (n <= 0)
			break;
	}
	if (fa >= 0)
		close(fa);
	if (fb >= 0)
		close(fb);
	return same;
}

static int same_link(const char *a, const char *b)
{
	char x[4096], y[4096];
	ssize_t n = readlink(a, x, sizeof x), m = readlink(b, y, sizeof y);
	return n > 0 && n == m && !memcmp(x, y, n);
}

static int in_foreign_tree(void)
{
	return strstr(root, "/var/lib/bpk/roots/") != NULL;
}

static int account_file(const char *path)
{
	return !strcmp(path, "etc/passwd") || !strcmp(path, "etc/group") || !strcmp(path, "etc/shadow");
}

static void merge_accounts(const char *src, const char *dst)
{
	char *add = read_file(src), *have = read_file(dst), *line, *next;
	int fd = open(dst, O_WRONLY | O_APPEND | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || !add)
		die("%s: %s", dst, strerror(errno));
	if (have && *have && have[strlen(have) - 1] != '\n' && write(fd, "\n", 1) != 1)
		die("%s: %s", dst, strerror(errno));
	for (line = add; *line; line = next) {
		size_t n = strcspn(line, ":\n");
		const char *q;
		int found = 0;
		next = line + strcspn(line, "\n");
		if (*next)
			next++;
		if (line[n] != ':')
			continue;
		for (q = have; q && *q && !found; q += strcspn(q, "\n"), q += *q == '\n')
			found = !strncmp(q, line, n + 1);
		if (!found && write(fd, line, next - line) != next - line)
			die("%s: %s", dst, strerror(errno));
	}
	if (fsync(fd) < 0 || close(fd) < 0)
		die("%s: %s", dst, strerror(errno));
	unlink(src);
	free(add);
	free(have);
}

static const struct entry *find_entry(const struct pkg *p, const char *path)
{
	size_t i;
	if (!p)
		return NULL;
	for (i = 0; i < p->nent; i++)
		if (!strcmp(p->ent[i].path, path))
			return &p->ent[i];
	return NULL;
}

static int user_modified(const struct pkg *old, const char *path)
{
	const struct entry *e = find_entry(old, path);
	char *abs, hex[65];
	int r;
	if (!e || e->type != 'f')
		return 1;
	abs = rp(path);
	r = hash_file(abs, hex) < 0 || strcmp(hex, e->data);
	free(abs);
	return r;
}

void copy_file(const char *src, const char *dst)
{
	struct stat st;
	if (lstat(src, &st) < 0)
		die("%s: %s", src, strerror(errno));
	unlink(dst);
	if (S_ISLNK(st.st_mode)) {
		char t[4096];
		ssize_t n = readlink(src, t, sizeof t - 1);
		if (n < 0)
			die("%s: %s", src, strerror(errno));
		t[n] = 0;
		if (symlink(t, dst) < 0)
			die("%s: %s", dst, strerror(errno));
		return;
	}
	{
		int in = open(src, O_RDONLY | O_CLOEXEC), out;
		char buf[65536];
		ssize_t n;
		if (in < 0)
			die("%s: %s", src, strerror(errno));
		out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, st.st_mode & 07777);
		if (out < 0)
			die("%s: %s", dst, strerror(errno));
		while ((n = read(in, buf, sizeof buf)) != 0) {
			ssize_t off = 0;
			if (n < 0) {
				if (errno == EINTR)
					continue;
				die("%s: %s", src, strerror(errno));
			}
			while (off < n) {
				ssize_t w = write(out, buf + off, n - off);
				if (w <= 0)
					die("%s: %s", dst, strerror(errno));
				off += w;
			}
		}
		fchown(out, st.st_uid, st.st_gid);
		fchmod(out, st.st_mode & 07777);
		if (fsync(out) < 0 || close(out) < 0)
			die("%s: %s", dst, strerror(errno));
		close(in);
	}
}

static void move_into(const char *src, const char *dst)
{
	if (rename(src, dst) == 0)
		return;
	if (errno == EXDEV) {
		char *tmp = fmt("%s.bpk-new", dst);
		copy_file(src, tmp);
		if (rename(tmp, dst) < 0)
			die("%s: %s", dst, strerror(errno));
		unlink(src);
		free(tmp);
		return;
	}
	die("%s: %s", dst, strerror(errno));
}

static int owned_by_other(char **names, int n, struct pkg **all, const char *who, const char *path, char type)
{
	int i;
	for (i = 0; i < n; i++) {
		const struct entry *e;
		if (!strcmp(names[i], who) || !all[i])
			continue;
		e = find_entry(all[i], path);
		if (e && (type == 0 || e->type == type))
			return i;
	}
	return -1;
}

static void mkdir_parents(const char *path)
{
	char *d = xstrdup(path), *slash = strrchr(d, '/');
	struct stat st;
	if (slash && slash != d) {
		*slash = 0;
		if (lstat(d, &st) < 0)
			mkdir_p(d, 0755);
		else if (!S_ISDIR(st.st_mode))
			die("%s: not a directory", d);
	}
	free(d);
}

static void apply(const char *staging, struct pkg *p, struct pkg *old, char **names, int n, struct pkg **all)
{
	size_t i;
	for (i = 0; i < p->nent; i++) {
		struct entry *e = &p->ent[i];
		char *dst = rp(e->path);
		struct stat st;
		if (e->type == 'd') {
			if (lstat(dst, &st) == 0 && !S_ISDIR(st.st_mode)) {
				const struct entry *oe = find_entry(old, e->path);
				if (!oe || oe->type == 'd' || unlink(dst) < 0)
					die("%s: exists and is not a directory", dst);
			}
			if (lstat(dst, &st) < 0) {
				mkdir_parents(dst);
				if (mkdir(dst, 0700) < 0)
					die("%s: %s", dst, strerror(errno));
				if (!getuid())
					lchown(dst, 0, 0);
				chmod(dst, e->mode);
			}
		}
		free(dst);
	}
	for (i = 0; i < p->nent; i++) {
		struct entry *e = &p->ent[i];
		char *src, *dst;
		struct stat st;
		if (e->type == 'd')
			continue;
		src = fmt("%s/%s", staging, e->path);
		dst = rp(e->path);
		if (lstat(src, &st) == 0) {
			struct stat dt;
			mkdir_parents(dst);
			if (in_foreign_tree() && !force && lstat(dst, &dt) == 0 && !S_ISDIR(dt.st_mode) &&
			    owned_by_other(names, n, all, p->name, e->path, 0) >= 0)
				unlink(src);
			else if (account_file(e->path) && lstat(dst, &dt) == 0 && S_ISREG(dt.st_mode))
				merge_accounts(src, dst);
			else if (is_backup(p, e->path) && lstat(dst, &dt) == 0 && !S_ISDIR(dt.st_mode) &&
			    (!old || user_modified(old, e->path))) {
				char *alt = fmt("%s.bpknew", dst);
				struct stat at;
				if (lstat(alt, &at) == 0 && S_ISDIR(at.st_mode))
					die("%s is a directory", alt);
				move_into(src, alt);
				warn("%s kept, new version saved as %s.bpknew", dst, dst);
				free(alt);
			} else {
				if (lstat(dst, &dt) == 0 && S_ISDIR(dt.st_mode) && rmdir(dst) < 0)
					die("%s: cannot replace this directory: %s", dst, strerror(errno));
				move_into(src, dst);
			}
		}
		free(src);
		free(dst);
	}
	if (old) {
		i = old->nent;
		while (i--) {
			struct entry *e = &old->ent[i];
			char *dst;
			if (find_entry(p, e->path) || owned_by_other(names, n, all, p->name, e->path, 0) >= 0)
				continue;
			dst = rp(e->path);
			if (e->type == 'd') {
				rmdir(dst);
			} else if (is_backup(old, e->path) && user_modified(old, e->path)) {
				char *save = fmt("%s.bpksave", dst);
				rename(dst, save);
				free(save);
			} else {
				unlink(dst);
			}
			free(dst);
		}
	}
}

static struct pkg *load_staged(const char *staging)
{
	char *ip = fmt("%s/.PKGINFO", staging), *mp = fmt("%s/.MANIFEST", staging);
	char *info, *man;
	struct pkg *p;
	struct stat a, b;
	if (lstat(ip, &a) < 0 || lstat(mp, &b) < 0 || !S_ISREG(a.st_mode) || !S_ISREG(b.st_mode))
		die("%s: not a bpk package", staging);
	info = read_file(ip);
	man = read_file(mp);
	if (!info || !man)
		die("%s: not a bpk package", staging);
	p = parse_pkg(info, 0, man);
	free(info);
	free(man);
	free(ip);
	free(mp);
	if (!valid_name(p->name) || !valid_version(p->version) || !valid_release(p->release))
		die("package has an invalid name or version");
	return p;
}

int path_ok(const char *path)
{
	const char *s = path;
	if (!*s || *s == '/')
		return 0;
	while (*s) {
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (!l || (l == 1 && s[0] == '.') || (l == 2 && s[0] == '.' && s[1] == '.'))
			return 0;
		s += l;
		if (*s)
			s++;
	}
	return path[strlen(path) - 1] != '/' && !strchr(path, '\t') && !strchr(path, '\n');
}

static void verify_staged(const char *staging, const struct pkg *p)
{
	size_t i;
	for (i = 0; i < p->nent; i++) {
		const struct entry *e = &p->ent[i];
		char *src, hex[65];
		struct stat st;
		if (!path_ok(e->path) || !strcmp(e->path, ".PKGINFO") || !strcmp(e->path, ".MANIFEST"))
			die("package contains an unsafe path: %s", e->path);
		src = fmt("%s/%s", staging, e->path);
		{
			char *q = src + strlen(staging) + 1;
			for (; (q = strchr(q, '/')); q++) {
				*q = 0;
				if (lstat(src, &st) < 0 || !S_ISDIR(st.st_mode))
					die("package path %s goes through something that is not a directory", e->path);
				*q = '/';
			}
		}
		if (lstat(src, &st) < 0)
			die("package is missing %s", e->path);
		if (e->type == 'f' && (st.st_mode & 07777) != e->mode)
			die("package entry %s has a different mode than its manifest", e->path);
		if ((e->type == 'f' && !S_ISREG(st.st_mode)) || (e->type == 'd' && !S_ISDIR(st.st_mode)) ||
		    (e->type == 'l' && !S_ISLNK(st.st_mode)))
			die("package entry %s has the wrong type", e->path);
		if (e->type == 'f' && (hash_file(src, hex) < 0 || strcmp(hex, e->data)))
			die("checksum mismatch for %s", e->path);
		if (e->type == 'l') {
			char t[4096];
			ssize_t n = readlink(src, t, sizeof t - 1);
			if (n < 0 || (t[n] = 0, strcmp(t, e->data)))
				die("symbolic link %s does not match the manifest", e->path);
		}
		free(src);
	}
}

static void remove_files(struct pkg *p, char **names, int n, struct pkg **all);

static void recover(void)
{
	char *j = journal_path(), *text = read_file(j);
	free(j);
	if (!text)
		return;
	recovering = 1;
	if (!strncmp(text, "install ", 8)) {
		char *staging = text + 8, *nl = strchr(staging, '\n'), *ip;
		struct stat st;
		if (nl)
			*nl = 0;
		ip = fmt("%s/.PKGINFO", staging);
		if (lstat(ip, &st) == 0) {
			struct pkg *p = load_staged(staging), *old = db_load(p->name), **all;
			char **names;
			int n;
			warn("finishing the interrupted installation of %s", p->name);
			load_all(&names, &n, &all);
			apply(staging, p, old, names, n, all);
			sync();
			db_write(p);
			free_all(names, n, all);
			free_pkg(p);
			free_pkg(old);
		} else {
			warn("an interrupted installation left no files to resume from (%s)", staging);
		}
		free(ip);
		journal_clear();
		rm_rf(staging);
	} else if (!strncmp(text, "remove ", 7)) {
		char *name = text + 7, *nl = strchr(name, '\n');
		struct pkg *p;
		if (nl)
			*nl = 0;
		p = db_load(name);
		if (p) {
			struct pkg **all;
			char **names, *db;
			int n, i;
			warn("finishing the interrupted removal of %s", name);
			load_all(&names, &n, &all);
			for (i = 0; i < n; i++)
				if (all[i] && !strcmp(names[i], name)) {
					free_pkg(all[i]);
					all[i] = NULL;
				}
			remove_files(p, names, n, all);
			db = db_path(name);
			unlink(db);
			fsync_dir(db);
			free(db);
			free_all(names, n, all);
			free_pkg(p);
		}
		journal_clear();
	} else {
		journal_clear();
	}
	recovering = 0;
	free(text);
}

static int lock_fd = -1;
static char **lock_paths;
static int nlock_paths;

void lock_db(void)
{
	char *path;
	setup_db();
	path = fmt("%s/" DB_DIR "/lock", root);
	{
		int i;
		for (i = 0; i < nlock_paths; i++)
			if (!strcmp(path, lock_paths[i])) {
				free(path);
				return;
			}
	}
	lock_fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (lock_fd < 0 && errno == EACCES && geteuid())
		die("changing packages needs root: try doas bpk ...");
	if (lock_fd < 0)
		die("%s: %s", path, strerror(errno));
	if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0 && errno != ENOSYS) {
		if (errno != EAGAIN)
			die("%s: %s", path, strerror(errno));
		warn("waiting for another bpk to finish");
		if (flock(lock_fd, LOCK_EX) < 0)
			die("%s: %s", path, strerror(errno));
	}
	lock_paths = xrealloc(lock_paths, (nlock_paths + 1) * sizeof *lock_paths);
	lock_paths[nlock_paths++] = path;
	recover();
}

void load_all(char ***names, int *n, struct pkg ***all)
{
	int i;
	*names = db_names(n);
	*all = xmalloc((*n + 1) * sizeof **all);
	for (i = 0; i < *n; i++)
		(*all)[i] = db_load((*names)[i]);
}

void free_all(char **names, int n, struct pkg **all)
{
	int i;
	for (i = 0; i < n; i++) {
		free(names[i]);
		free_pkg(all[i]);
	}
	free(names);
	free(all);
}

static int running_bishop(void)
{
	char *text = read_file("/etc/os-release");
	int yes = text && (!strncmp(text, "ID=bishop\n", 10) || strstr(text, "\nID=bishop\n"));
	free(text);
	return yes;
}

static int busybox_link(const char *path, const struct stat *st)
{
	char t[256];
	ssize_t n;
	if (!S_ISLNK(st->st_mode) || (n = readlink(path, t, sizeof t - 1)) < 7 || n == sizeof t - 1)
		return 0;
	t[n] = 0;
	return !strcmp(t + n - 7, "busybox") && (n == 7 || t[n - 8] == '/');
}

static char *posts[64];
static int nposts;

static void run_posts(void)
{
	int i;
	for (i = 0; i < nposts; i++) {
		char *cmd = fmt("sh /usr/lib/bpk/post/%s", posts[i]);
		if (system(cmd))
			warn("%s: the step after the install failed", posts[i]);
		free(cmd);
		free(posts[i]);
	}
	nposts = 0;
}

static int install_one(const char *file, const char *want_sha, char **batch, int nbatch)
{
	char *abs = realpath(file, NULL), *tmpbase, *staging, *copy;
	char *argv[] = { "tar", "-xf", NULL, "-C", NULL, NULL };
	struct pkg *p;
	if (!abs)
		die("%s: %s", file, strerror(errno));
	tmpbase = fmt("%s/" DB_DIR "/tmp", root);
	staging = make_temp_dir(tmpbase);
	copy = fmt("%s.bpk", staging);
	copy_file(abs, copy);
	if (want_sha) {
		char hex[65];
		if (hash_file(copy, hex) < 0 || strcmp(hex, want_sha)) {
			unlink(copy);
			rm_rf(staging);
			die("%s: checksum does not match the repository index", file);
		}
	}
	argv[2] = copy;
	argv[4] = staging;
	if (run(argv, NULL)) {
		unlink(copy);
		rm_rf(staging);
		die("%s: cannot extract", file);
	}
	unlink(copy);
	free(copy);
	p = load_staged(staging);
	verify_staged(staging, p);
	install_staged(staging, p, batch, nbatch);
	free(staging);
	free(tmpbase);
	free(abs);
	return 0;
}

void install_staged(char *staging, struct pkg *p, char **batch, int nbatch)
{
	char *jtext;
	struct pkg *old, **all;
	char **names;
	int n, i, problems = 0;
	size_t k;
	old = db_load(p->name);
	for (i = 0; i < p->ndepends && !force; i++) {
		struct pkg *d = db_load(p->depends[i]);
		if (!d && !has_word(batch, nbatch, p->depends[i])) {
			warn("%s needs %s, which is not installed", p->name, p->depends[i]);
			problems++;
		}
		free_pkg(d);
	}
	load_all(&names, &n, &all);
	for (k = 0; k < p->nent; k++) {
		const struct entry *e = &p->ent[k];
		char *dst = rp(e->path);
		struct stat st;
		if (lstat(dst, &st) == 0) {
			int other = owned_by_other(names, n, all, p->name, e->path, e->type == 'd' ? 'd' : 0);
			const struct entry *oe = find_entry(old, e->path);
			if (e->type == 'd') {
				if (!S_ISDIR(st.st_mode) && !(oe && oe->type != 'd')) {
					warn("%s: exists and is not a directory", dst);
					problems++;
				}
			} else if (S_ISDIR(st.st_mode)) {
				if (!(oe && oe->type == 'd')) {
					warn("%s: is a directory in the filesystem", dst);
					problems++;
				}
			} else if (other >= 0 && strcmp(names[other], p->name)) {
				char *mine = fmt("%s/%s", staging, e->path);
				int shared = S_ISREG(st.st_mode) ? same_content(mine, dst) : S_ISLNK(st.st_mode) && same_link(mine, dst);
				free(mine);
				if (!force && !shared && in_foreign_tree()) {
					warn("%s: also owned by %s, keeping its file", dst, names[other]);
				} else if (!force && !shared) {
					warn("%s: also owned by %s", dst, names[other]);
					problems++;
				}
			} else if (!find_entry(old, e->path) && !is_backup(p, e->path) && !account_file(e->path) && !force &&
				   !busybox_link(dst, &st) && !(S_ISREG(st.st_mode) && !st.st_size && in_foreign_tree())) {
				warn("%s: exists in the filesystem", dst);
				problems++;
			}
		}
		free(dst);
	}
	if (problems) {
		rm_rf(staging);
		die("%s: not installed (%d problem%s, use -f to override)", p->name, problems, problems > 1 ? "s" : "");
	}
	sync();
	{
		char *full = realpath(staging, NULL);
		if (!full)
			die("%s: %s", staging, strerror(errno));
		jtext = fmt("install %s\n", full);
		free(full);
	}
	journal_set(jtext);
	apply(staging, p, old, names, n, all);
	sync();
	db_write(p);
	free_all(names, n, all);
	journal_clear();
	rm_rf(staging);
	if (!*root && find_entry(p, "sbin/init") && running_bishop() && kill(1, SIGHUP) < 0 && errno != EPERM)
		warn("could not ask init to restart: %s", strerror(errno));
	{
		char *post = fmt("usr/lib/bpk/post/%s", p->name);
		if (!*root && !noscripts && nposts < 64 && find_entry(p, post))
			posts[nposts++] = xstrdup(p->name);
		free(post);
	}
	if (old)
		printf("upgraded %s %s -> %s\n", p->name, pkg_ver(old), pkg_ver(p));
	else
		printf("installed %s %s\n", p->name, pkg_ver(p));
	free_pkg(p);
	free_pkg(old);
	free(jtext);
}

struct repo_pkg {
	char *name, *version, *release, *sha, *file, *desc;
	char **deps;
	int ndeps;
};

static struct repo_pkg *repo;
static size_t nrepo;
static char **extra_repos;
static int nextra;

static int is_digit(int c)
{
	return c >= '0' && c <= '9';
}

static int is_alpha(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int vercmp(const char *a, const char *b)
{
	while (*a || *b) {
		const char *sa, *sb;
		size_t la, lb;
		int c;
		while (*a && *a != '~' && !is_digit(*a) && !is_alpha(*a))
			a++;
		while (*b && *b != '~' && !is_digit(*b) && !is_alpha(*b))
			b++;
		if (*a == '~' || *b == '~') {
			if (*a != '~')
				return 1;
			if (*b != '~')
				return -1;
			a++;
			b++;
			continue;
		}
		if (!*a || !*b)
			break;
		if (is_digit(*a) != is_digit(*b))
			return is_digit(*a) ? 1 : -1;
		if (is_digit(*a)) {
			while (*a == '0')
				a++;
			while (*b == '0')
				b++;
			for (sa = a; is_digit(*a); a++)
				;
			for (sb = b; is_digit(*b); b++)
				;
		} else {
			for (sa = a; is_alpha(*a); a++)
				;
			for (sb = b; is_alpha(*b); b++)
				;
		}
		la = a - sa;
		lb = b - sb;
		if (is_digit(*sa) && la != lb)
			return la > lb ? 1 : -1;
		c = strncmp(sa, sb, la < lb ? la : lb);
		if (c)
			return c > 0 ? 1 : -1;
		if (la != lb)
			return la > lb ? 1 : -1;
	}
	if (*a)
		return 1;
	if (*b)
		return -1;
	return 0;
}

static int pkg_newer(const char *v1, const char *r1, const char *v2, const char *r2)
{
	int c = vercmp(v1, v2);
	unsigned long a, b;
	if (c)
		return c;
	a = strtoul(r1, NULL, 10);
	b = strtoul(r2, NULL, 10);
	return a > b ? 1 : a < b ? -1 : 0;
}

static void load_repo(const char *dir, const char *base)
{
	char *path = fmt("%s/INDEX", dir), *text = read_file(path), *line, *next;
	if (!text) {
		if (base != dir)
			warn("%s: no package list yet (run 'bpk update')", base);
		else
			warn("%s: no package index (run 'bpk index %s')", dir, dir);
		free(path);
		return;
	}
	for (line = text; line && *line; line = next) {
		char *f[7], *p = line;
		int i;
		struct repo_pkg *rp;
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		for (i = 0; i < 6; i++) {
			char *t = strchr(p, '\t');
			if (!t)
				break;
			*t = 0;
			f[i] = p;
			p = t + 1;
		}
		if (i < 6 || !valid_name(f[0]) || !valid_version(f[1]) || !valid_release(f[2]) || strlen(f[3]) != 64 ||
		    strchr(f[4], '/') || f[4][0] == '.') {
			warn("%s: skipping a malformed index line", path);
			continue;
		}
		f[6] = p;
		repo = xrealloc(repo, (nrepo + 1) * sizeof *repo);
		rp = &repo[nrepo++];
		rp->name = xstrdup(f[0]);
		rp->version = xstrdup(f[1]);
		rp->release = xstrdup(f[2]);
		rp->sha = xstrdup(f[3]);
		rp->file = fmt("%s/%s", base, f[4]);
		for (p = f[5]; *p; p++)
			if (*p == ',')
				*p = ' ';
		rp->deps = split_words(f[5], &rp->ndeps);
		rp->desc = xstrdup(f[6]);
	}
	free(text);
	free(path);
}

static void load_repos(void)
{
	static int loaded;
	char *conf, *text, *line, *next;
	int i;
	if (loaded++)
		return;
	conf = fmt("%s/etc/bpk.conf", root);
	text = read_file(conf);
	for (i = 0; i < nextra; i++)
		load_repo(extra_repos[i], extra_repos[i]);
	for (line = text; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		while (*line == ' ' || *line == '\t')
			line++;
		if (!strncmp(line, "repo", 4) && (line[4] == ' ' || line[4] == '\t')) {
			char *dir = line + 5, *abs;
			while (*dir == ' ' || *dir == '\t')
				dir++;
			dir[strcspn(dir, " \t")] = 0;
			abs = *dir == '/' ? fmt("%s%s", root, dir) : repo_remote(dir) ? repo_cache(dir) : NULL;
			if (abs)
				load_repo(abs, *dir == '/' ? abs : dir);
			else
				warn("%s: repository paths must be absolute", conf);
			free(abs);
		}
	}
	free(text);
	free(conf);
	if (!nrepo && !nsources)
		die("no package repository (add 'repo /path' to /etc/bpk.conf or use -R dir)");
}

static struct repo_pkg *repo_best(const char *name)
{
	struct repo_pkg *best = NULL;
	size_t i;
	for (i = 0; i < nrepo; i++)
		if (!strcmp(repo[i].name, name) &&
		    (!best || pkg_newer(repo[i].version, repo[i].release, best->version, best->release) > 0))
			best = &repo[i];
	return best;
}

struct plan {
	struct repo_pkg **v;
	size_t n;
	const char **visiting;
	size_t nvisiting;
};

static int plan_has(struct plan *pl, const char *name)
{
	size_t i;
	for (i = 0; i < pl->n; i++)
		if (!strcmp(pl->v[i]->name, name))
			return 1;
	for (i = 0; i < pl->nvisiting; i++)
		if (!strcmp(pl->visiting[i], name))
			return 1;
	return 0;
}

int confirm(const char *title, char **items, int n)
{
	char line[16];
	int i, col = 0;
	if (assume_yes || !n || !isatty(0) || !isatty(1))
		return 1;
	printf("%s (%d):\n", title, n);
	for (i = 0; i < n; i++) {
		int len = strlen(items[i]) + 3;
		if (col && col + len > 80) {
			putchar('\n');
			col = 0;
		}
		printf("  %s%s", items[i], i + 1 < n ? "," : "");
		col += len;
	}
	printf("\nContinue? [Y/n] ");
	fflush(stdout);
	if (!fgets(line, sizeof line, stdin))
		return 0;
	if (!strchr(line, '\n')) {
		int c;
		while ((c = getchar()) != EOF && c != '\n')
			;
	}
	return line[0] == '\n' || line[0] == 'y' || line[0] == 'Y';
}

static int distance(const char *a, const char *b, int max)
{
	int la = strlen(a), lb = strlen(b), i, j, r[3][64], best;
	if (la >= 63 || lb >= 63 || abs(la - lb) > max)
		return max + 1;
	for (j = 0; j <= lb; j++)
		r[0][j] = j;
	for (i = 1; i <= la; i++) {
		int *cur = r[i % 3], *up = r[(i - 1) % 3], *up2 = r[(i + 1) % 3];
		cur[0] = best = i;
		for (j = 1; j <= lb; j++) {
			int v = up[j - 1] + (a[i - 1] != b[j - 1]);
			if (up[j] + 1 < v)
				v = up[j] + 1;
			if (cur[j - 1] + 1 < v)
				v = cur[j - 1] + 1;
			if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && up2[j - 2] + 1 < v)
				v = up2[j - 2] + 1;
			cur[j] = v;
			if (v < best)
				best = v;
		}
		if (best > max)
			return max + 1;
	}
	return r[la % 3][lb];
}

static void consider(char **best, int *score, const char *spec, const char *name, const char *want)
{
	int d = distance(want, name, 2), i, j;
	if (d > 2) {
		if (strlen(want) < 4 || !strstr(name, want))
			return;
		d = 3;
	}
	for (i = 0; i < 5; i++)
		if (best[i] && !strcmp(best[i], spec))
			return;
	for (i = 0; i < 5 && best[i] && score[i] <= d; i++)
		;
	if (i == 5)
		return;
	free(best[4]);
	for (j = 4; j > i; j--) {
		best[j] = best[j - 1];
		score[j] = score[j - 1];
	}
	best[i] = xstrdup(spec);
	score[i] = d;
}

static void not_found(const char *name)
{
	char *best[5] = { 0 };
	int score[5], i;
	size_t k;
	load_repos();
	for (k = 0; k < nrepo; k++)
		consider(best, score, repo[k].name, repo[k].name, name);
	for (i = 0; i < nsources; i++) {
		size_t n = 0;
		struct fpkg *ix = read_index(&sources[i], &n);
		for (k = 0; ix && k < n; k++) {
			char *spec = fmt("%s/%s", sources[i].name, ix[k].f[F_NAME]);
			consider(best, score, spec, ix[k].f[F_NAME], name);
			free(spec);
		}
		free_index(ix, n);
	}
	if (!best[0])
		die("%s: not found in Bishop or any source (bpk search WORD looks for it, bpk update refreshes the lists)",
		    name);
	dprintf(2, "bpk: %s: not found. Did you mean:", name);
	for (i = 0; i < 5 && best[i]; i++)
		dprintf(2, " %s", best[i]);
	dprintf(2, "\n");
	exit(1);
}

static void resolve(struct plan *pl, const char *name, int explicit)
{
	struct repo_pkg *rp;
	struct pkg *inst;
	int i;
	if (plan_has(pl, name))
		return;
	rp = repo_best(name);
	inst = db_load(name);
	if (!rp) {
		if (inst) {
			free_pkg(inst);
			return;
		}
		if (explicit)
			not_found(name);
		die("%s: not found in any repository", name);
	}
	if (inst && pkg_newer(rp->version, rp->release, inst->version, inst->release) <= 0 && !(explicit && force)) {
		if (explicit && verbose)
			printf("%s %s-%s is up to date\n", name, inst->version, inst->release);
		free_pkg(inst);
		return;
	}
	free_pkg(inst);
	pl->visiting = xrealloc(pl->visiting, (pl->nvisiting + 1) * sizeof *pl->visiting);
	pl->visiting[pl->nvisiting++] = rp->name;
	for (i = 0; i < rp->ndeps; i++)
		resolve(pl, rp->deps[i], 0);
	pl->nvisiting--;
	pl->v = xrealloc(pl->v, (pl->n + 1) * sizeof *pl->v);
	pl->v[pl->n++] = rp;
}

static struct pkg *peek_info(const char *file)
{
	const char *tmpdir = getenv("TMPDIR");
	char *tmp = make_temp_dir(tmpdir && *tmpdir ? tmpdir : "/tmp"), *ip = fmt("%s/.PKGINFO", tmp), *text;
	char *a[] = { "tar", "-xf", (char *)file, "-C", tmp, ".PKGINFO", NULL };
	struct pkg *p = NULL;
	struct stat st;
	if (!run(a, NULL) && lstat(ip, &st) == 0 && S_ISREG(st.st_mode) && (text = read_file(ip))) {
		p = parse_pkg(text, 0, NULL);
		free(text);
	}
	rm_rf(tmp);
	free(ip);
	free(tmp);
	if (!p || !valid_name(p->name))
		die("%s: not a bpk package", file);
	return p;
}

static int run_plan(struct plan *pl, char **files, int nfiles)
{
	char **batch = xmalloc((pl->n + nfiles + 1) * sizeof *batch);
	struct pkg **info = xmalloc((nfiles + 1) * sizeof *info);
	char *done = calloc(nfiles + 1, 1);
	size_t i;
	int k, left = nfiles;
	if (!done)
		die("out of memory");
	for (i = 0; i < pl->n; i++)
		batch[i] = xstrdup(pl->v[i]->name);
	for (k = 0; k < nfiles; k++) {
		info[k] = peek_info(files[k]);
		batch[pl->n + k] = xstrdup(info[k]->name);
	}
	{
		char **it = xmalloc((pl->n + nfiles + 1) * sizeof *it);
		for (i = 0; i < pl->n; i++) {
			struct pkg *old = db_load(pl->v[i]->name);
			it[i] = old ? fmt("%s %s-%s -> %s-%s", pl->v[i]->name, old->version, old->release, pl->v[i]->version,
					  pl->v[i]->release)
				    : fmt("%s %s-%s", pl->v[i]->name, pl->v[i]->version, pl->v[i]->release);
			free_pkg(old);
		}
		for (k = 0; k < nfiles; k++)
			it[pl->n + k] = fmt("%s %s-%s", info[k]->name, info[k]->version, info[k]->release);
		if (!confirm("Bishop packages to install or upgrade", it, pl->n + nfiles))
			die("nothing was changed");
		free_words(it, pl->n + nfiles);
	}
	for (i = 0; i < pl->n; i++)
		if (repo_remote(pl->v[i]->file)) {
			char *url = pl->v[i]->file;
			printf("downloading %s\n", strrchr(url, '/') + 1);
			pl->v[i]->file = repo_fetch(url, pl->v[i]->sha);
			free(url);
		}
	for (i = 0; i < pl->n; i++) {
		install_one(pl->v[i]->file, pl->v[i]->sha, batch, pl->n + nfiles);
		if (!strncmp(pl->v[i]->file, root, strlen(root)) && strstr(pl->v[i]->file, "/" DB_DIR "/downloads/"))
			unlink(pl->v[i]->file);
	}
	while (left) {
		int progress = 0;
		for (k = 0; k < nfiles; k++) {
			int d, ready = 1, m;
			if (done[k])
				continue;
			for (d = 0; d < info[k]->ndepends && ready; d++)
				for (m = 0; m < nfiles; m++)
					if (!done[m] && m != k && !strcmp(info[m]->name, info[k]->depends[d]))
						ready = 0;
			if (!ready)
				continue;
			install_one(files[k], NULL, batch, pl->n + nfiles);
			done[k] = 1;
			left--;
			progress = 1;
		}
		if (!progress)
			for (k = 0; k < nfiles; k++)
				if (!done[k]) {
					install_one(files[k], NULL, batch, pl->n + nfiles);
					done[k] = 1;
					left--;
					break;
				}
	}
	for (i = 0; i < pl->n + nfiles; i++)
		free(batch[i]);
	for (k = 0; k < nfiles; k++)
		free_pkg(info[k]);
	free(info);
	free(done);
	free(batch);
	run_posts();
	return 0;
}

int is_foreign_spec(const char *a)
{
	const char *slash = strchr(a, '/');
	size_t l = strlen(a);
	char *src;
	int r;
	if (!slash || slash == a || strchr(slash + 1, '/') || !slash[1] || *a == '.' || (l > 4 && !strcmp(a + l - 4, ".bpk")))
		return 0;
	load_sources();
	src = fmt("%.*s", (int)(slash - a), a);
	r = find_source(src) != NULL;
	free(src);
	return r;
}

static int is_file_arg(const char *a)
{
	size_t l = strlen(a);
	return !is_foreign_spec(a) && (strchr(a, '/') || (l > 4 && !strcmp(a + l - 4, ".bpk")));
}

const char *pkg_ver(const struct pkg *p)
{
	static char buf[4][600];
	static int slot;
	char *b = buf[slot++ & 3];
	snprintf(b, 600, *p->release ? "%s-%s" : "%s", p->version, p->release);
	return b;
}

static char **read_auto_bishop(int *n)
{
	char *path = fmt("%s/" DB_DIR "/auto", root), *text = read_file(path), *c, **v;
	for (c = text; c && *c; c++)
		if (*c == '\n')
			*c = ' ';
	v = split_words(text, n);
	free(text);
	free(path);
	return v;
}

static void write_auto_bishop(char **v, int n)
{
	char *path = fmt("%s/" DB_DIR "/auto", root);
	struct buf b = { 0 };
	int i;
	for (i = 0; i < n; i++)
		if (v[i])
			bprintf(&b, "%s\n", v[i]);
	write_atomic(path, b.s ? b.s : "", b.len);
	free(b.s);
	free(path);
}

static void run_plan_marked(struct plan *pl, char **files, int nfiles, char **asked, int nasked)
{
	int na, i, j;
	char **au = read_auto_bishop(&na);
	au = xrealloc(au, (na + pl->n + 1) * sizeof *au);
	for (i = 0; i < nasked; i++)
		for (j = 0; j < na; j++)
			if (au[j] && !strcmp(au[j], asked[i])) {
				free(au[j]);
				au[j] = NULL;
			}
	for (j = 0; j < (int)pl->n; j++) {
		struct pkg *inst = db_load(pl->v[j]->name);
		if (!inst && !has_word(asked, nasked, pl->v[j]->name) && !has_word(au, na, pl->v[j]->name))
			au[na++] = xstrdup(pl->v[j]->name);
		free_pkg(inst);
	}
	run_plan(pl, files, nfiles);
	write_auto_bishop(au, na);
	free_words(au, na);
}

static int cmd_autoremove(void)
{
	char **names, **au, **gone;
	struct pkg **all;
	int n, na, i, j, ng = 0, changed = 1;
	char *keep;
	lock_db();
	load_all(&names, &n, &all);
	au = read_auto_bishop(&na);
	keep = xmalloc(n + 1);
	for (i = 0; i < n; i++)
		keep[i] = !has_word(au, na, names[i]) || !all[i];
	while (changed) {
		changed = 0;
		for (i = 0; i < n; i++)
			for (j = 0; keep[i] && all[i] && j < all[i]->ndepends; j++) {
				int k;
				for (k = 0; k < n; k++)
					if (!keep[k] && !strcmp(names[k], all[i]->depends[j]))
						keep[k] = changed = 1;
			}
	}
	gone = xmalloc((n + 1) * sizeof *gone);
	for (i = 0; i < n; i++)
		if (!keep[i])
			gone[ng++] = xstrdup(names[i]);
	free_all(names, n, all);
	free(keep);
	if (ng)
		remove_packages(ng, gone);
	for (i = 0; i < ng; i++)
		for (j = 0; j < na; j++)
			if (au[j] && !strcmp(au[j], gone[i])) {
				free(au[j]);
				au[j] = NULL;
			}
	if (ng)
		write_auto_bishop(au, na);
	free_words(au, na);
	free_words(gone, ng);
	return foreign_autoremove(ng);
}

static int cmd_install(int argc, char **argv)
{
	struct plan pl = { 0 };
	char **files = xmalloc((argc + 1) * sizeof *files), **foreign = xmalloc((argc + 1) * sizeof *foreign);
	int i, nfiles = 0, names = 0, nforeign = 0;
	if (!argc)
		die("install: no package given");
	for (i = 0; i < argc; i++)
		if (!is_file_arg(argv[i]))
			break;
	if (i < argc && lists_missing()) {
		printf("Downloading the package lists first...\n");
		update_lists(0);
	}
	lock_db();
	load_sources();
	for (i = 0; i < argc; i++) {
		if (!is_foreign_spec(argv[i]) && !is_file_arg(argv[i]) && nsources) {
			const char *pin = pinned(argv[i]);
			struct pkg *inst = NULL;
			if (!pin || !strcmp(pin, "bishop")) {
				load_repos();
				inst = db_load(argv[i]);
			}
			if (pin ? strcmp(pin, "bishop") : !inst && !repo_best(argv[i])) {
				char *spec = foreign_pick(argv[i]);
				if (!spec)
					not_found(argv[i]);
				argv[i] = spec;
			}
			free_pkg(inst);
		}
		if (is_foreign_spec(argv[i]))
			foreign[nforeign++] = argv[i];
		else if (is_file_arg(argv[i]))
			files[nfiles++] = argv[i];
		else
			names++;
	}
	for (i = 0; i < nfiles; i++) {
		size_t l = strlen(files[i]);
		if (access(files[i], F_OK) < 0 && !(l > 4 && !strcmp(files[i] + l - 4, ".bpk")))
			die("%s: neither a package file nor SOURCE/NAME with a configured source", files[i]);
	}
	if (nforeign && !names && !nfiles) {
		foreign_install(foreign, nforeign);
		free(files);
		free(foreign);
		return 0;
	}
	if (names) {
		load_repos();
		for (i = 0; i < argc; i++)
			if (!is_file_arg(argv[i]) && !is_foreign_spec(argv[i])) {
				struct pkg *inst = db_load(argv[i]);
				size_t before = pl.n;
				resolve(&pl, argv[i], 1);
				if (pl.n == before && inst)
					printf("%s %s-%s is already installed\n", inst->name, inst->version, inst->release);
				free_pkg(inst);
			}
	}
	run_plan_marked(&pl, files, nfiles, argv, argc);
	if (nforeign)
		foreign_install(foreign, nforeign);
	free(pl.v);
	free(pl.visiting);
	free(files);
	free(foreign);
	return 0;
}


static int cmd_upgrade(void)
{
	struct plan pl = { 0 };
	int n, i;
	char **names;
	update_lists(1);
	lock_db();
	load_sources();
	load_repos();
	names = db_names(&n);
	for (i = 0; i < n; i++)
		if (!held(names[i]))
			resolve(&pl, names[i], 0);
	run_plan_marked(&pl, NULL, 0, NULL, 0);
	if (!foreign_upgrade() && !pl.n)
		printf("everything is up to date\n");
	for (i = 0; i < n; i++)
		free(names[i]);
	free(names);
	free(pl.v);
	free(pl.visiting);
	return 0;
}

static int cmd_search(int argc, char **argv)
{
	size_t i, j;
	load_sources();
	load_repos();
	for (i = 0; i < nrepo; i++) {
		struct repo_pkg *rp = &repo[i];
		struct pkg *inst;
		int dup = 0;
		for (j = 0; j < i; j++)
			if (!strcmp(repo[j].name, rp->name))
				dup = 1;
		if (dup || repo_best(rp->name) != rp)
			rp = repo_best(rp->name);
		if (dup)
			continue;
		if (argc && !strstr(rp->name, argv[0]) && !strstr(rp->desc, argv[0]))
			continue;
		inst = db_load(rp->name);
		printf("%s %s-%s", rp->name, rp->version, rp->release);
		if (inst)
			printf(" [installed %s-%s]", inst->version, inst->release);
		printf("\n    %s\n", rp->desc);
		free_pkg(inst);
	}
	return foreign_search(argc, argv);
}

static int cmd_index(int argc, char **argv)
{
	DIR *d;
	struct dirent *e;
	char **v = NULL, *tmpbase;
	int n = 0, i;
	struct buf b = { 0 };
	const char *tmpdir = getenv("TMPDIR");
	if (argc != 1)
		die("usage: bpk index dir");
	d = opendir(argv[0]);
	if (!d)
		die("%s: %s", argv[0], strerror(errno));
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		if (l > 4 && !strcmp(e->d_name + l - 4, ".bpk") && e->d_name[0] != '.') {
			v = xrealloc(v, (n + 1) * sizeof *v);
			v[n++] = xstrdup(e->d_name);
		}
	}
	closedir(d);
	if (n)
		qsort(v, n, sizeof *v, name_cmp);
	tmpbase = xstrdup(tmpdir && *tmpdir ? tmpdir : "/tmp");
	bput(&b, "", 0);
	for (i = 0; i < n; i++) {
		char *file = fmt("%s/%s", argv[0], v[i]), *tmp = make_temp_dir(tmpbase), *ip, *text, hex[65];
		char *a[] = { "tar", "-xf", file, "-C", tmp, ".PKGINFO", NULL };
		struct pkg *p;
		int k;
		if (run(a, NULL) || hash_file(file, hex) < 0)
			die("%s: not a readable package", file);
		ip = fmt("%s/.PKGINFO", tmp);
		text = read_file(ip);
		if (!text)
			die("%s: not a bpk package", file);
		p = parse_pkg(text, 0, NULL);
		if (!valid_name(p->name) || !valid_version(p->version) || !valid_release(p->release))
			die("%s: invalid package information", file);
		bprintf(&b, "%s\t%s\t%s\t%s\t%s\t", p->name, p->version, p->release, hex, v[i]);
		for (k = 0; k < p->ndepends; k++)
			bprintf(&b, "%s%s", k ? "," : "", p->depends[k]);
		bprintf(&b, "\t%s\n", p->desc);
		rm_rf(tmp);
		free_pkg(p);
		free(text);
		free(ip);
		free(tmp);
		free(file);
		free(v[i]);
	}
	free(v);
	{
		char *idx = fmt("%s/INDEX", argv[0]);
		write_atomic(idx, b.s, b.len);
		free(idx);
	}
	printf("%d package%s indexed\n", n, n == 1 ? "" : "s");
	free(b.s);
	free(tmpbase);
	return 0;
}

static void remove_files(struct pkg *p, char **names, int n, struct pkg **all)
{
	size_t i = p->nent;
	while (i--) {
		struct entry *e = &p->ent[i];
		char *dst = rp(e->path);
		if (e->type == 'd') {
			if (owned_by_other(names, n, all, p->name, e->path, 'd') < 0)
				rmdir(dst);
		} else if (owned_by_other(names, n, all, p->name, e->path, 0) >= 0) {
			;
		} else if (is_backup(p, e->path) && user_modified(p, e->path)) {
			char *save = fmt("%s.bpksave", dst);
			if (rename(dst, save) == 0)
				warn("%s saved as %s", dst, save);
			free(save);
		} else if (unlink(dst) < 0 && errno != ENOENT) {
			warn("%s: %s", dst, strerror(errno));
		}
		free(dst);
	}
}

static int cmd_remove(int argc, char **argv)
{
	int k;
	load_sources();
	for (k = 0; k < argc; k++)
		if (!is_foreign_spec(argv[k]) && !strchr(argv[k], '/')) {
			struct pkg *p = db_load(argv[k]);
			char *spec = p ? NULL : foreign_installed(argv[k]);
			if (spec)
				argv[k] = spec;
			free_pkg(p);
		}
	for (k = 0; k < argc && !is_foreign_spec(argv[k]); k++)
		;
	if (k == argc && argc && !confirm("Packages to remove", argv, argc))
		die("nothing was changed");
	return remove_packages(argc, argv);
}

int remove_packages(int argc, char **argv)
{
	char **names;
	struct pkg **all;
	int n, i, j, k;
	if (!argc)
		die("remove: no package given");
	for (k = 0; k < argc; k++)
		if (is_foreign_spec(argv[k]))
			return foreign_remove(argv, argc);
	lock_db();
	load_all(&names, &n, &all);
	for (k = 0; k < argc; k++) {
		int found = 0;
		for (i = 0; i < n; i++)
			if (!strcmp(names[i], argv[k]))
				found = 1;
		if (!found)
			die("%s is not installed", argv[k]);
		for (i = 0; i < n && !force; i++) {
			if (!all[i] || has_word(argv, argc, names[i]))
				continue;
			for (j = 0; j < all[i]->ndepends; j++)
				if (!strcmp(all[i]->depends[j], argv[k]))
					die("%s is needed by %s (use -f to override)", argv[k], names[i]);
		}
	}
	for (k = 0; k < argc; k++) {
		struct pkg *p = NULL;
		char *jtext, *db;
		int dup = 0;
		for (j = 0; j < k; j++)
			if (!strcmp(argv[j], argv[k]))
				dup = 1;
		if (dup)
			continue;
		for (i = 0; i < n; i++)
			if (!strcmp(names[i], argv[k])) {
				p = all[i];
				all[i] = NULL;
			}
		if (!p)
			die("%s: the database entry cannot be read", argv[k]);
		jtext = fmt("remove %s\n", p->name);
		journal_set(jtext);
		remove_files(p, names, n, all);
		db = db_path(p->name);
		unlink(db);
		fsync_dir(db);
		journal_clear();
		printf("removed %s %s\n", p->name, pkg_ver(p));
		free(db);
		free(jtext);
		free_pkg(p);
	}
	free_all(names, n, all);
	return 0;
}

static int cmd_list(void)
{
	int n, i;
	char **names = db_names(&n);
	for (i = 0; i < n; i++) {
		struct pkg *p = db_load(names[i]);
		if (p)
			printf("%s %s\n", p->name, pkg_ver(p));
		free_pkg(p);
		free(names[i]);
	}
	free(names);
	return foreign_list();
}

static struct pkg *need(const char *name)
{
	struct pkg *p = db_load(name);
	if (!p)
		die("%s is not installed", name);
	return p;
}

static int cmd_info(int argc, char **argv)
{
	int i;
	for (i = 0; i < argc; i++) {
		struct pkg *p;
		struct buf b = { 0 };
		if (strchr(argv[i], '/') > argv[i] && argv[i][0] != '.' && !strstr(argv[i], ".bpk")) {
			foreign_info(argv[i]);
			if (i + 1 < argc)
				putchar('\n');
			continue;
		}
		p = need(argv[i]);
		size_t k, files = 0;
		info_text(&b, p);
		for (k = 0; k < p->nent; k++)
			files += p->ent[k].type != 'd';
		fputs(b.s, stdout);
		printf("files = %zu\n", files);
		if (i + 1 < argc)
			putchar('\n');
		free(b.s);
		free_pkg(p);
	}
	return 0;
}

static int cmd_files(int argc, char **argv)
{
	int i;
	for (i = 0; i < argc; i++) {
		const char *saved = root, *name = argv[i];
		char *sroot = foreign_root(argv[i], &name);
		struct pkg *p;
		size_t k;
		if (sroot)
			root = sroot;
		p = need(name);
		for (k = 0; k < p->nent; k++)
			printf("/%s%s\n", p->ent[k].path, p->ent[k].type == 'd' ? "/" : "");
		free_pkg(p);
		root = saved;
		free(sroot);
	}
	return 0;
}

static int cmd_owner(int argc, char **argv)
{
	char **names;
	struct pkg **all;
	int n, i, k, ret = 0;
	load_all(&names, &n, &all);
	for (k = 0; k < argc; k++) {
		const char *path = argv[k];
		int found = 0;
		while (*path == '/')
			path++;
		for (i = 0; i < n; i++) {
			const struct entry *e = find_entry(all[i], path);
			if (e) {
				printf("/%s is owned by %s %s-%s\n", path, names[i], all[i]->version, all[i]->release);
				found = 1;
			}
		}
		if (!found) {
			warn("/%s is not owned by any package", path);
			ret = 1;
		}
	}
	free_all(names, n, all);
	return ret;
}

static int no_modes(const char *path)
{
	struct statfs f;
	return statfs(path, &f) == 0 && f.f_type == 0x4d44;
}

static int check_pkg(struct pkg *p)
{
	size_t k;
	int bad = 0;
	for (k = 0; k < p->nent; k++) {
		const struct entry *e = &p->ent[k];
		char *dst = rp(e->path), hex[65];
		struct stat st;
		const char *what = NULL;
		if (lstat(dst, &st) < 0)
			what = "missing";
		else if (e->type == 'd' && !S_ISDIR(st.st_mode))
			what = "not a directory";
		else if (e->type == 'l' && !S_ISLNK(st.st_mode))
			what = "not a symbolic link";
		else if (e->type == 'f' && !S_ISREG(st.st_mode))
			what = "not a regular file";
		else if (e->type == 'f' && (hash_file(dst, hex) < 0 || strcmp(hex, e->data)))
			what = is_backup(p, e->path) ? NULL : "modified";
		else if (e->type == 'l') {
			char t[4096];
			ssize_t n = readlink(dst, t, sizeof t - 1);
			if (n < 0 || (t[n] = 0, strcmp(t, e->data)))
				what = "link target changed";
		} else if (e->type == 'f' && (st.st_mode & 07777) != e->mode && !no_modes(dst))
			what = "mode changed";
		if (what) {
			printf("%s: /%s: %s\n", p->name, e->path, what);
			bad = 1;
		}
		free(dst);
	}
	return bad;
}

static int cmd_check(int argc, char **argv)
{
	int ret = 0, i, n;
	char **names = argc ? argv : db_names(&n);
	if (argc)
		n = argc;
	for (i = 0; i < n; i++) {
		struct pkg *p = need(names[i]);
		ret |= check_pkg(p);
		free_pkg(p);
	}
	if (!ret && verbose)
		printf("all files are intact\n");
	return ret;
}

void walk_tree(struct walk *w, const char *rel)
{
	char *dir = *rel ? fmt("%s/%s", w->base, rel) : xstrdup(w->base);
	DIR *d = opendir(dir);
	struct dirent *e;
	char **v = NULL;
	int n = 0, i;
	if (!d)
		die("%s: %s", dir, strerror(errno));
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (!*rel && (!strcmp(e->d_name, ".PKGINFO") || !strcmp(e->d_name, ".MANIFEST")))
			die("the package tree may not contain %s", e->d_name);
		v = xrealloc(v, (n + 1) * sizeof *v);
		v[n++] = xstrdup(e->d_name);
	}
	closedir(d);
	qsort(v, n, sizeof *v, name_cmp);
	for (i = 0; i < n; i++) {
		char *r = *rel ? fmt("%s/%s", rel, v[i]) : xstrdup(v[i]);
		char *abs = fmt("%s/%s", w->base, r);
		struct stat st;
		struct entry *en;
		if (!path_ok(r))
			die("unsupported file name in the package: %s", r);
		if (lstat(abs, &st) < 0)
			die("%s: %s", abs, strerror(errno));
		w->p->ent = xrealloc(w->p->ent, (w->p->nent + 1) * sizeof *w->p->ent);
		en = &w->p->ent[w->p->nent++];
		en->path = r;
		en->mode = st.st_mode & 07777;
		if (S_ISDIR(st.st_mode)) {
			en->type = 'd';
			en->data = xstrdup("-");
			walk_tree(w, r);
		} else if (S_ISLNK(st.st_mode)) {
			char t[4096];
			ssize_t l = readlink(abs, t, sizeof t - 1);
			if (l < 0)
				die("%s: %s", abs, strerror(errno));
			t[l] = 0;
			if (strchr(t, '\t') || strchr(t, '\n'))
				die("unsupported link target in the package: %s", r);
			en->type = 'l';
			en->data = xstrdup(t);
		} else if (S_ISREG(st.st_mode)) {
			char hex[65];
			if (hash_file(abs, hex) < 0)
				die("%s: %s", abs, strerror(errno));
			en->type = 'f';
			en->data = xstrdup(hex);
			w->size += st.st_size;
		} else {
			die("unsupported file type in the package: %s", r);
		}
		free(abs);
		free(v[i]);
	}
	free(v);
	free(dir);
}

static char *var_value(char *vars, const char *key)
{
	char *line = vars;
	size_t kl = strlen(key);
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			size_t l = nl ? (size_t)(nl - line - kl - 1) : strlen(line + kl + 1);
			char *v = xmalloc(l + 1);
			memcpy(v, line + kl + 1, l);
			v[l] = 0;
			return v;
		}
		line = nl ? nl + 1 : NULL;
	}
	return xstrdup("");
}

static const char *phase1 =
	"set -e\n"
	". \"$RECIPE/recipe\"\n"
	"echo \"name=$name\"\n"
	"echo \"version=$version\"\n"
	"echo \"release=$release\"\n"
	"echo \"desc=$desc\"\n"
	"echo \"depends=$depends\"\n"
	"echo \"makedepends=$makedepends\"\n"
	"echo \"backup=$backup\"\n"
	"echo \"source=$source\"\n"
	"echo \"split=$split\"\n"
	"echo \"devdepends=$devdepends\"\n"
	"for s in $split; do eval \"echo \\\"depends_$s=\\$depends_$s\\\"\"; done\n"
	"echo \"sha256sums=$sha256sums\"\n";

static const char *phase2 =
	"set -e\n"
	"build() { :; }\n"
	"package() { :; }\n"
	"finish() { :; }\n"
	". \"$RECIPE/recipe\"\n"
	"cd \"$SRC\"\n"
	"build\n"
	"cd \"$SRC\"\n"
	"package\n"
	"cd \"$PKG\"\n"
	"finish\n"
	"case \" $split \" in *' dev '*) ;; *) exit 0 ;; esac\n"
	"cd \"$PKG\"\n"
	"for f in usr/include usr/lib/pkgconfig usr/share/pkgconfig usr/lib/cmake usr/share/cmake usr/share/aclocal \\\n"
	"	usr/share/gir-1.0 usr/share/vala usr/lib/*.a usr/lib/*.so usr/bin/*-config; do\n"
	"	[ -e \"$f\" ] || [ -L \"$f\" ] || continue\n"
	"	case $f in *.so) [ -L \"$f\" ] || continue ;; esac\n"
	"	mkdir -p \"$PKG.dev/${f%/*}\"\n"
	"	mv \"$f\" \"$PKG.dev/$f\"\n"
	"done\n"
	"for d in usr/share usr/lib usr/bin usr; do rmdir \"$d\" 2> /dev/null || :; done\n";

static char *source_cache(void)
{
	const char *set = getenv("BPK_SOURCES"), *home = getenv("HOME");
	char *dir = set && *set ? xstrdup(set) : fmt("%s/var/cache/bpk/sources", root);
	if (!(set && *set) && geteuid() && home) {
		free(dir);
		dir = fmt("%s/.cache/bpk/sources", home);
	}
	mkdir_p(dir, 0755);
	return dir;
}

static char *remote_source(const char *spec, const char *sum)
{
	const char *sep = strstr(spec, "::"), *url = sep ? sep + 2 : spec, *slash = strrchr(url, '/');
	char *name = sep ? fmt("%.*s", (int)(sep - spec), spec) : xstrdup(slash + 1), *dir, *path, *part, hex[65];
	if (strlen(sum) != 64 || sum[strspn(sum, "0123456789abcdef")])
		die("%s: a downloaded source needs its SHA-256", url);
	if (!*name || strchr(name, '/') || *name == '.')
		die("%s: give the file a name with NAME::URL", url);
	dir = source_cache();
	path = fmt("%s/%.16s-%s", dir, sum, name);
	if (hash_file(path, hex) < 0 || strcmp(hex, sum)) {
		part = fmt("%s.part", path);
		if (fetch(url, part))
			die("%s: download failed", url);
		if (hash_file(part, hex) < 0 || strcmp(hex, sum)) {
			unlink(part);
			die("%s: checksum mismatch, it is %s", url, hex);
		}
		if (rename(part, path) < 0)
			die("%s: %s", path, strerror(errno));
		free(part);
	}
	free(dir);
	free(name);
	return path;
}

static int is_archive(const char *name)
{
	static const char *const ends[] = { ".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz", ".tar.zst", ".tar.bz2", ".tbz2" };
	size_t i, l = strlen(name), e;
	for (i = 0; i < sizeof ends / sizeof *ends; i++)
		if ((e = strlen(ends[i])) < l && !strcmp(name + l - e, ends[i]))
			return 1;
	return 0;
}

static void write_package(struct pkg *p, const char *tree, const char *outdir, int zip)
{
	struct walk w = { p, tree, 0 };
	struct buf b = { 0 }, m = { 0 };
	const char *sde = getenv("SOURCE_DATE_EPOCH");
	char *ip = fmt("%s/.PKGINFO", tree), *mp = fmt("%s/.MANIFEST", tree);
	char *out = fmt("%s/%s-%s-%s.bpk", outdir, p->name, p->version, p->release), *tmpout = fmt("%s.tmp", out);
	char *epoch = fmt("--mtime=@%lld", sde && *sde ? atoll(sde) : (long long)time(NULL));
	char *a[] = { "tar", zip ? "-czf" : "-cf", tmpout, "--owner=0", "--group=0", epoch, "-C", (char *)tree, ".", NULL };
	walk_tree(&w, "");
	p->size = w.size;
	info_text(&b, p);
	write_atomic(ip, b.s, b.len);
	manifest_text(&m, p);
	write_atomic(mp, m.s ? m.s : "", m.len);
	chmod(ip, 0644);
	chmod(mp, 0644);
	if (run(a, NULL)) {
		unlink(tmpout);
		die("%s: cannot write the package", out);
	}
	if (rename(tmpout, out) < 0)
		die("%s: %s", out, strerror(errno));
	printf("%s\n", out);
	free(b.s);
	free(m.s);
	free(ip);
	free(mp);
	free(out);
	free(tmpout);
	free(epoch);
}

struct build {
	char *recipe, *work, *src, *tree, *vars;
	const char *outdir;
	int zip;
};

static void prepare_build(struct build *b, const char *dir)
{
	const char *tmpdir = getenv("TMPDIR");
	char *file;
	mkdir_p(b->outdir, 0755);
	b->recipe = realpath(dir, NULL);
	if (!b->recipe)
		die("%s: %s", dir, strerror(errno));
	file = fmt("%s/recipe", b->recipe);
	if (access(file, F_OK) < 0)
		die("%s: no recipe file", dir);
	free(file);
	b->work = make_temp_dir(tmpdir && *tmpdir ? tmpdir : "/tmp");
	b->src = fmt("%s/src", b->work);
	b->tree = fmt("%s/pkg", b->work);
	mkdir_p(b->src, 0755);
	mkdir_p(b->tree, 0755);
	setenv("RECIPE", b->recipe, 1);
	setenv("SRC", b->src, 1);
	setenv("PKG", b->tree, 1);
}

static void read_recipe(struct build *b, const char *dir)
{
	char *path = fmt("%s/vars", b->work), *sh[] = { "sh", "-c", (char *)phase1, NULL };
	if (run(sh, path)) {
		rm_rf(b->work);
		die("%s: the recipe could not be read", dir);
	}
	b->vars = read_file(path);
	if (!b->vars)
		die("out of memory");
	free(path);
}

static char **recipe_words(const struct build *b, const char *name, int *n)
{
	char *value = var_value(b->vars, name), **words = split_words(value, n);
	free(value);
	return words;
}

static struct pkg *new_pkg(void)
{
	struct pkg *p = calloc(1, sizeof *p);
	if (!p)
		die("out of memory");
	return p;
}

static struct pkg *described_pkg(const struct build *b)
{
	struct pkg *p = new_pkg();
	p->name = var_value(b->vars, "name");
	p->version = var_value(b->vars, "version");
	p->release = var_value(b->vars, "release");
	p->desc = var_value(b->vars, "desc");
	if (!*p->release) {
		free(p->release);
		p->release = xstrdup("1");
	}
	p->depends = recipe_words(b, "depends", &p->ndepends);
	p->makedepends = recipe_words(b, "makedepends", &p->nmakedepends);
	p->backup = recipe_words(b, "backup", &p->nbackup);
	if (!valid_name(p->name))
		die("recipe: invalid or missing name");
	if (!valid_version(p->version))
		die("recipe: invalid or missing version");
	if (!valid_release(p->release))
		die("recipe: release must be a number");
	return p;
}

static void check_makedepends(const struct pkg *p)
{
	char *db = fmt("%s/" DB_DIR "/installed", root);
	int i;
	for (i = 0; i < p->nmakedepends && access(db, F_OK) == 0; i++) {
		struct pkg *d = db_load(p->makedepends[i]);
		if (!d)
			die("%s needs %s to build, which is not installed", p->name, p->makedepends[i]);
		free_pkg(d);
	}
	free(db);
}

static void add_source(const struct build *b, const char *spec, const char *sum)
{
	const char *sep = strstr(spec, "::"), *base;
	int remote = repo_remote(sep ? sep + 2 : spec);
	char hex[65], *path;
	if (remote)
		path = remote_source(spec, sum);
	else
		path = *spec == '/' ? xstrdup(spec) : fmt("%s/%s", b->recipe, spec);
	base = strrchr(path, '/') + (remote ? 18 : 1);
	if (hash_file(path, hex) < 0)
		die("%s: %s", path, strerror(errno));
	if (strcmp(sum, "SKIP") && strcmp(sum, hex))
		die("%s: checksum mismatch", spec);
	if (is_archive(base)) {
		char *tar[] = { "tar", "-xf", path, "--no-same-owner", "-C", b->src, NULL };
		if (run(tar, NULL))
			die("%s: cannot extract", spec);
	} else {
		char *to = fmt("%s/%s", b->src, base);
		copy_file(path, to);
		free(to);
	}
	free(path);
}

static void add_sources(const struct build *b)
{
	int n, nsums, i;
	char **specs = recipe_words(b, "source", &n), **sums = recipe_words(b, "sha256sums", &nsums);
	if (n != nsums)
		die("recipe: %d sources but %d checksums", n, nsums);
	for (i = 0; i < n; i++)
		add_source(b, specs[i], sums[i]);
	free_words(specs, n);
	free_words(sums, nsums);
}

static void run_build(const struct build *b, const char *name)
{
	char *sh[] = { "sh", "-c", (char *)phase2, NULL };
	int status = run(sh, NULL);
	if (!status)
		return;
	if (keep_build)
		die("%s: build failed (status %d), its files are in %s", name, status, b->work);
	rm_rf(b->work);
	die("%s: build failed (status %d)", name, status);
}

static void write_part(const struct build *b, const struct pkg *p, const char *part)
{
	int dev = !strcmp(part, "dev");
	char *tree = fmt("%s/pkg.%s", b->work, part), *key, *extra, *all;
	struct pkg *d;
	if (access(tree, F_OK) < 0) {
		free(tree);
		return;
	}
	d = new_pkg();
	d->name = fmt("%s-%s", p->name, part);
	if (!valid_name(d->name))
		die("recipe: invalid part name %s", part);
	d->version = xstrdup(p->version);
	d->release = xstrdup(p->release);
	d->desc = fmt("%s (%s)", p->desc, dev ? "files to build with it" : part);
	key = dev ? xstrdup("devdepends") : fmt("depends_%s", part);
	extra = var_value(b->vars, key);
	all = fmt("%s %s", dev ? p->name : "", extra);
	d->depends = split_words(all, &d->ndepends);
	write_package(d, tree, b->outdir, b->zip);
	free(key);
	free(extra);
	free(all);
	free(tree);
	free_pkg(d);
}

static int cmd_build(int argc, char **argv)
{
	struct build b = { 0 };
	struct pkg *p;
	int only_sources = 0, nparts, i;
	char **parts;
	b.outdir = ".";
	for (; argc > 1; argc--, argv++) {
		if (!strcmp(argv[0], "-z"))
			b.zip = 1;
		else if (!strcmp(argv[0], "-s"))
			only_sources = 1;
		else if (argc > 2 && !strcmp(argv[0], "-o")) {
			b.outdir = argv[1];
			argc--;
			argv++;
		} else
			break;
	}
	if (argc != 1)
		die("usage: bpk build [-s] [-z] [-o dir] recipe-dir");
	prepare_build(&b, argv[0]);
	read_recipe(&b, argv[0]);
	p = described_pkg(&b);
	if (!force && !only_sources)
		check_makedepends(p);
	add_sources(&b);
	if (!only_sources) {
		run_build(&b, p->name);
		write_package(p, b.tree, b.outdir, b.zip);
		parts = recipe_words(&b, "split", &nparts);
		for (i = 0; i < nparts; i++)
			write_part(&b, p, parts[i]);
		free_words(parts, nparts);
	}
	rm_rf(b.work);
	free_pkg(p);
	free(b.recipe);
	free(b.work);
	free(b.src);
	free(b.tree);
	free(b.vars);
	return 0;
}

static void short_help(void)
{
	printf("bpk installs, upgrades and removes software.\n\n"
	       "  bpk install NAME...     install (from Bishop, else Debian, Arch, AUR, Alpine; arch/NAME picks one)\n"
	       "  bpk delete NAME...      uninstall (remove works too)\n"
	       "  bpk upgrade             refresh the lists, then upgrade everything\n"
	       "  bpk search WORD         find software\n"
	       "  bpk info NAME           details of a package\n"
	       "  bpk list                what is installed\n\n"
	       "-y answers yes to every question. bpk help shows everything.\n");
	exit(0);
}

static void usage(void)
{
	dprintf(2, "usage: bpk [-r root] [-R repo] [-f] [-n] [-s] [-y] [-k] [-v] command [args]\n"
		   "  build [-o dir] recipe-dir   build a package from a recipe\n"
		   "  install name|source/name|file.bpk...\n"
		   "                              install packages and their dependencies\n"
		   "  upgrade                     upgrade every package with a newer version\n"
		   "  update [source...]          download the package lists of online repositories and sources\n"
		   "  search [word...]            list packages available in the repositories\n"
		   "  index dir                   write the index of a package directory\n"
		   "  keygen secret-key-file      make a key to sign a repository\n"
		   "  sign secret-key-file dir|file  sign the index of a repository, or a file\n"
		   "  verify file                 check file.sig against the trusted Bishop keys\n"
		   "  remove name...              remove packages\n"
		   "  autoremove                  remove foreign packages nothing needs any more\n"
		   "  run source [command...]     run a command in the view of a foreign source\n"
		   "  list                        list installed packages\n"
		   "  info name|source/name...    show package details\n"
		   "  files name...               list the files of packages\n"
		   "  owner path...               find the package owning a file\n"
		   "  check [name...]             verify installed files\n"
		   "  vercmp deb|arch|apk A B     compare two versions the way that format does\n");
	exit(2);
}

int main(int argc, char **argv)
{
	int i = 1;
	const char *cmd, *self = argc ? strrchr(argv[0], '/') : NULL;
	self = self ? self + 1 : argc ? argv[0] : "bpk";
	if (strcmp(self, "bpk")) {
		if (getenv("BPK_ROOT") && geteuid() == getuid())
			root = getenv("BPK_ROOT");
		return shim_main(self, argv);
	}
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--noconfirm")) {
			assume_yes = 1;
			continue;
		}
		if (!strcmp(argv[i], "-r") && i + 1 < argc) {
			char *r = argv[++i];
			size_t l = strlen(r);
			while (l > 0 && r[l - 1] == '/')
				r[--l] = 0;
			root = r;
		} else if (!strcmp(argv[i], "-R") && i + 1 < argc) {
			extra_repos = xrealloc(extra_repos, (nextra + 1) * sizeof *extra_repos);
			extra_repos[nextra++] = argv[++i];
		} else if (!strcmp(argv[i], "-f"))
			force = 1;
		else if (!strcmp(argv[i], "-v"))
			verbose = 1;
		else if (!strcmp(argv[i], "-n"))
			nodeps = 1;
		else if (!strcmp(argv[i], "-s"))
			noscripts = 1;
		else if (!strcmp(argv[i], "-y"))
			assume_yes = 1;
		else if (!strcmp(argv[i], "-k"))
			keep_build = 1;
		else
			usage();
	}
	if (i >= argc)
		short_help();
	cmd = argv[i++];
	if (!strcmp(cmd, "help") || !strcmp(cmd, "--help") || !strcmp(cmd, "-h"))
		usage();
	if (!strcmp(cmd, "show"))
		cmd = "info";
	else if (!strcmp(cmd, "purge") || !strcmp(cmd, "uninstall") || !strcmp(cmd, "delete"))
		cmd = "remove";
	else if (!strcmp(cmd, "full-upgrade") || !strcmp(cmd, "dist-upgrade"))
		cmd = "upgrade";
	else if (!strcmp(cmd, "add"))
		cmd = "install";
	argc -= i;
	argv += i;
	umask(022);
	if (strcmp(cmd, "build") && strcmp(cmd, "install") && strcmp(cmd, "remove") && strcmp(cmd, "upgrade") &&
	    strcmp(cmd, "autoremove") &&
	    strcmp(cmd, "index") && strcmp(cmd, "sign") && strcmp(cmd, "keygen") && strcmp(cmd, "verify")) {
		char *j = journal_path();
		struct stat st;
		if (lstat(j, &st) == 0)
			warn("an operation was interrupted; the next install, remove or upgrade will complete it");
		free(j);
	}
	if (!strcmp(cmd, "build"))
		return cmd_build(argc, argv);
	if (!strcmp(cmd, "install"))
		return cmd_install(argc, argv);
	if (!strcmp(cmd, "upgrade"))
		return cmd_upgrade();
	if (!strcmp(cmd, "vercmp"))
		return cmd_vercmp(argc, argv);
	if (!strcmp(cmd, "update"))
		return cmd_update(argc, argv);
	if (!strcmp(cmd, "search"))
		return cmd_search(argc, argv);
	if (!strcmp(cmd, "index"))
		return cmd_index(argc, argv);
	if (!strcmp(cmd, "sign"))
		return cmd_sign(argc, argv);
	if (!strcmp(cmd, "keygen"))
		return cmd_keygen(argc, argv);
	if (!strcmp(cmd, "verify"))
		return cmd_verify(argc, argv);
	if (!strcmp(cmd, "remove"))
		return cmd_remove(argc, argv);
	if (!strcmp(cmd, "autoremove"))
		return cmd_autoremove();
	if (!strcmp(cmd, "run"))
		return cmd_run(argc, argv);
	if (!strcmp(cmd, "list"))
		return cmd_list();
	if (!strcmp(cmd, "info"))
		return cmd_info(argc, argv);
	if (!strcmp(cmd, "files"))
		return cmd_files(argc, argv);
	if (!strcmp(cmd, "owner"))
		return cmd_owner(argc, argv);
	if (!strcmp(cmd, "check"))
		return cmd_check(argc, argv);
	usage();
	return 2;
}
