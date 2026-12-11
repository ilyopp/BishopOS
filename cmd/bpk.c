#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sha256.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define DB_DIR "var/lib/bpk"

struct entry {
	char type;
	unsigned mode;
	char *data;
	char *path;
};

struct pkg {
	char *name, *version, *release, *desc;
	char **depends, **makedepends, **backup;
	int ndepends, nmakedepends, nbackup;
	unsigned long long size;
	struct entry *ent;
	size_t nent;
};

struct buf {
	char *s;
	size_t len, cap;
};

static const char *root = "";
static int force, verbose;
static unsigned tmp_counter;

static void die(const char *fmt, ...)
{
	va_list ap;
	char msg[1024];
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	fflush(stdout);
	dprintf(2, "bpk: %s\n", msg);
	exit(1);
}

static void warn(const char *fmt, ...)
{
	va_list ap;
	char msg[1024];
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	fflush(stdout);
	dprintf(2, "bpk: %s\n", msg);
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		die("out of memory");
	return p;
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p)
		die("out of memory");
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

static char *fmt(const char *f, ...)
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

static void bput(struct buf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

static void bprintf(struct buf *b, const char *f, ...)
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

static char *rp(const char *rel)
{
	return fmt("%s/%s", root, rel);
}

static char *read_file(const char *path)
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

static void write_atomic(const char *path, const char *data, size_t len)
{
	char *tmp = fmt("%s.tmp", path);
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

static void mkdir_p(const char *path, unsigned mode)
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

static void rm_rf(const char *path)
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

static char *make_temp_dir(const char *base)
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

static int run(char *const argv[], const char *out_path)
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

static int hash_file(const char *path, char hex[65])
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

static char **split_words(const char *s, int *n)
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

static int has_word(char **v, int n, const char *w)
{
	int i;
	for (i = 0; i < n; i++)
		if (!strcmp(v[i], w))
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

static void free_words(char **v, int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

static void free_pkg(struct pkg *p)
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

static struct pkg *db_load(const char *name)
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

static char **db_names(int *n)
{
	char *dir = fmt("%s/" DB_DIR "/installed", root);
	DIR *d = opendir(dir);
	struct dirent *e;
	char **v = NULL;
	*n = 0;
	free(dir);
	if (!d)
		return NULL;
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.' || (l > 4 && !strcmp(e->d_name + l - 4, ".tmp")))
			continue;
		v = xrealloc(v, (*n + 2) * sizeof *v);
		v[(*n)++] = xstrdup(e->d_name);
	}
	closedir(d);
	if (v) {
		qsort(v, *n, sizeof *v, name_cmp);
		v[*n] = NULL;
	}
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

static void setup_db(void)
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

static void copy_file(const char *src, const char *dst)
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

static void apply(const char *staging, struct pkg *p, struct pkg *old)
{
	size_t i;
	for (i = 0; i < p->nent; i++) {
		struct entry *e = &p->ent[i];
		char *dst = rp(e->path);
		struct stat st;
		if (e->type == 'd') {
			if (lstat(dst, &st) < 0) {
				if (mkdir(dst, e->mode) < 0 && errno != EEXIST)
					die("%s: %s", dst, strerror(errno));
				if (!getuid())
					lchown(dst, 0, 0);
			}
			if (lstat(dst, &st) == 0 && S_ISDIR(st.st_mode))
				chmod(dst, e->mode);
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
			if (is_backup(p, e->path) && lstat(dst, &dt) == 0 && (!old || user_modified(old, e->path))) {
				char *alt = fmt("%s.bpknew", dst);
				struct stat at;
				if (lstat(alt, &at) == 0 && S_ISDIR(at.st_mode))
					die("%s is a directory", alt);
				move_into(src, alt);
				warn("%s kept, new version saved as %s.bpknew", dst, dst);
				free(alt);
			} else {
				if (lstat(dst, &dt) == 0 && S_ISDIR(dt.st_mode) && rmdir(dst) < 0)
					die("%s: %s", dst, strerror(errno));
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
			if (find_entry(p, e->path))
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
	char *info = read_file(ip), *man = read_file(mp);
	struct pkg *p;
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

static int path_ok(const char *path)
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
	return !strchr(path, '\t') && !strchr(path, '\n');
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
		if (lstat(src, &st) < 0)
			die("package is missing %s", e->path);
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

static void recover(void)
{
	char *j = journal_path(), *text = read_file(j);
	free(j);
	if (!text)
		return;
	if (!strncmp(text, "install ", 8)) {
		char *staging = text + 8, *nl = strchr(staging, '\n'), *ip;
		struct stat st;
		if (nl)
			*nl = 0;
		ip = fmt("%s/.PKGINFO", staging);
		if (lstat(ip, &st) == 0) {
			struct pkg *p = load_staged(staging), *old = db_load(p->name);
			warn("finishing the interrupted installation of %s", p->name);
			apply(staging, p, old);
			sync();
			db_write(p);
			free_pkg(p);
			free_pkg(old);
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
		journal_clear();
		if (p) {
			warn("an interrupted removal of %s was found, run 'bpk remove %s' again", name, name);
			free_pkg(p);
		}
	} else {
		journal_clear();
	}
	free(text);
}

static void load_all(char ***names, int *n, struct pkg ***all)
{
	int i;
	*names = db_names(n);
	*all = xmalloc((*n + 1) * sizeof **all);
	for (i = 0; i < *n; i++)
		(*all)[i] = db_load((*names)[i]);
}

static void free_all(char **names, int n, struct pkg **all)
{
	int i;
	for (i = 0; i < n; i++) {
		free(names[i]);
		free_pkg(all[i]);
	}
	free(names);
	free(all);
}

static int install_one(const char *file, char **batch, int nbatch)
{
	char *abs = realpath(file, NULL), *tmpbase, *staging, *jtext;
	char *argv[] = { "tar", "-xf", NULL, "-C", NULL, NULL };
	struct pkg *p, *old, **all;
	char **names;
	int n, i, problems = 0;
	size_t k;
	if (!abs)
		die("%s: %s", file, strerror(errno));
	tmpbase = fmt("%s/" DB_DIR "/tmp", root);
	staging = make_temp_dir(tmpbase);
	argv[2] = abs;
	argv[4] = staging;
	if (run(argv, NULL)) {
		rm_rf(staging);
		die("%s: cannot extract", file);
	}
	p = load_staged(staging);
	verify_staged(staging, p);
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
			if (e->type == 'd') {
				if (!S_ISDIR(st.st_mode)) {
					warn("%s: exists and is not a directory", dst);
					problems++;
				}
			} else if (S_ISDIR(st.st_mode)) {
				warn("%s: is a directory in the filesystem", dst);
				problems++;
			} else if (other >= 0 && strcmp(names[other], p->name)) {
				if (!force) {
					warn("%s: also owned by %s", dst, names[other]);
					problems++;
				}
			} else if (!find_entry(old, e->path) && !is_backup(p, e->path) && !force) {
				warn("%s: exists in the filesystem", dst);
				problems++;
			}
		}
		free(dst);
	}
	free_all(names, n, all);
	if (problems) {
		rm_rf(staging);
		die("%s: not installed (%d problem%s, use -f to override)", p->name, problems, problems > 1 ? "s" : "");
	}
	jtext = fmt("install %s\n", staging);
	journal_set(jtext);
	apply(staging, p, old);
	sync();
	db_write(p);
	journal_clear();
	rm_rf(staging);
	if (old)
		printf("upgraded %s %s-%s -> %s-%s\n", p->name, old->version, old->release, p->version, p->release);
	else
		printf("installed %s %s-%s\n", p->name, p->version, p->release);
	free_pkg(p);
	free_pkg(old);
	free(jtext);
	free(staging);
	free(tmpbase);
	free(abs);
	return 0;
}

static int cmd_install(int argc, char **argv)
{
	int i;
	char **batch = xmalloc((argc + 1) * sizeof *batch);
	if (!argc)
		die("install: no package given");
	setup_db();
	recover();
	for (i = 0; i < argc; i++) {
		const char *b = strrchr(argv[i], '/');
		char *s = xstrdup(b ? b + 1 : argv[i]), *dash;
		dash = strrchr(s, '-');
		if (dash)
			*dash = 0;
		dash = strrchr(s, '-');
		if (dash)
			*dash = 0;
		batch[i] = s;
	}
	for (i = 0; i < argc; i++)
		install_one(argv[i], batch, argc);
	for (i = 0; i < argc; i++)
		free(batch[i]);
	free(batch);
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
	char **names;
	struct pkg **all;
	int n, i, j, k;
	if (!argc)
		die("remove: no package given");
	setup_db();
	recover();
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
		for (i = 0; i < n; i++)
			if (!strcmp(names[i], argv[k])) {
				p = all[i];
				all[i] = NULL;
			}
		jtext = fmt("remove %s\n", p->name);
		journal_set(jtext);
		remove_files(p, names, n, all);
		db = db_path(p->name);
		unlink(db);
		fsync_dir(db);
		journal_clear();
		printf("removed %s %s-%s\n", p->name, p->version, p->release);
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
			printf("%s %s-%s\n", p->name, p->version, p->release);
		free_pkg(p);
		free(names[i]);
	}
	free(names);
	return 0;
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
		struct pkg *p = need(argv[i]);
		struct buf b = { 0 };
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
		struct pkg *p = need(argv[i]);
		size_t k;
		for (k = 0; k < p->nent; k++)
			printf("/%s%s\n", p->ent[k].path, p->ent[k].type == 'd' ? "/" : "");
		free_pkg(p);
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
		} else if (e->type == 'f' && (st.st_mode & 07777) != e->mode)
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

struct walk {
	struct pkg *p;
	const char *base;
	unsigned long long size;
};

static void walk_tree(struct walk *w, const char *rel)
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
	"echo \"sha256sums=$sha256sums\"\n";

static const char *phase2 =
	"set -e\n"
	"build() { :; }\n"
	"package() { :; }\n"
	". \"$RECIPE/recipe\"\n"
	"cd \"$SRC\"\n"
	"build\n"
	"cd \"$SRC\"\n"
	"package\n";

static int cmd_build(int argc, char **argv)
{
	const char *outdir = ".";
	char *recipe, *work, *src, *pkgdir, *vars_path, *vars, *srcs, *sums, *out, *tmpout, *epoch_arg;
	char **srcv, **sumv;
	int nsrc, nsum, i;
	struct pkg *p;
	struct walk w;
	struct buf b = { 0 };
	const char *tmpdir = getenv("TMPDIR");
	char *sde = getenv("SOURCE_DATE_EPOCH");
	if (argc >= 2 && !strcmp(argv[0], "-o")) {
		outdir = argv[1];
		argc -= 2;
		argv += 2;
	}
	if (argc != 1)
		die("usage: bpk build [-o dir] recipe-dir");
	recipe = realpath(argv[0], NULL);
	if (!recipe)
		die("%s: %s", argv[0], strerror(errno));
	{
		char *r = fmt("%s/recipe", recipe);
		struct stat st;
		if (stat(r, &st) < 0)
			die("%s: no recipe file", argv[0]);
		free(r);
	}
	work = make_temp_dir(tmpdir && *tmpdir ? tmpdir : "/tmp");
	src = fmt("%s/src", work);
	pkgdir = fmt("%s/pkg", work);
	vars_path = fmt("%s/vars", work);
	mkdir_p(src, 0755);
	mkdir_p(pkgdir, 0755);
	setenv("RECIPE", recipe, 1);
	setenv("SRC", src, 1);
	setenv("PKG", pkgdir, 1);
	{
		char *a[] = { "sh", "-c", (char *)phase1, NULL };
		if (run(a, vars_path)) {
			rm_rf(work);
			die("%s: the recipe could not be read", argv[0]);
		}
	}
	vars = read_file(vars_path);
	p = calloc(1, sizeof *p);
	if (!vars || !p)
		die("out of memory");
	p->name = var_value(vars, "name");
	p->version = var_value(vars, "version");
	p->release = var_value(vars, "release");
	p->desc = var_value(vars, "desc");
	if (!*p->release) {
		free(p->release);
		p->release = xstrdup("1");
	}
	{
		char *d = var_value(vars, "depends"), *m = var_value(vars, "makedepends"), *bk = var_value(vars, "backup");
		p->depends = split_words(d, &p->ndepends);
		p->makedepends = split_words(m, &p->nmakedepends);
		p->backup = split_words(bk, &p->nbackup);
		free(d);
		free(m);
		free(bk);
	}
	if (!valid_name(p->name))
		die("recipe: invalid or missing name");
	if (!valid_version(p->version))
		die("recipe: invalid or missing version");
	if (!valid_release(p->release))
		die("recipe: release must be a number");
	for (i = 0; i < p->nmakedepends && !force; i++) {
		char *dbdir = fmt("%s/" DB_DIR "/installed", root);
		struct stat st;
		struct pkg *d;
		if (stat(dbdir, &st) == 0 && !(d = db_load(p->makedepends[i])))
			die("%s needs %s to build, which is not installed", p->name, p->makedepends[i]);
		free(dbdir);
	}
	srcs = var_value(vars, "source");
	sums = var_value(vars, "sha256sums");
	srcv = split_words(srcs, &nsrc);
	sumv = split_words(sums, &nsum);
	if (nsum != nsrc)
		die("recipe: %d sources but %d checksums", nsrc, nsum);
	for (i = 0; i < nsrc; i++) {
		char *path = srcv[i][0] == '/' ? xstrdup(srcv[i]) : fmt("%s/%s", recipe, srcv[i]);
		const char *base = strrchr(path, '/') + 1;
		size_t bl = strlen(base);
		char hex[65];
		if (hash_file(path, hex) < 0)
			die("%s: %s", path, strerror(errno));
		if (strcmp(sumv[i], "SKIP") && strcmp(sumv[i], hex))
			die("%s: checksum mismatch", srcv[i]);
		if (bl > 4 && !strcmp(base + bl - 4, ".tar")) {
			char *a[] = { "tar", "-xf", path, "-C", src, NULL };
			if (run(a, NULL))
				die("%s: cannot extract", srcv[i]);
		} else {
			char *dst = fmt("%s/%s", src, base);
			copy_file(path, dst);
			free(dst);
		}
		free(path);
	}
	{
		char *a[] = { "sh", "-c", (char *)phase2, NULL };
		int r = run(a, NULL);
		if (r) {
			rm_rf(work);
			die("%s: build failed (status %d)", p->name, r);
		}
	}
	w.p = p;
	w.base = pkgdir;
	w.size = 0;
	walk_tree(&w, "");
	p->size = w.size;
	info_text(&b, p);
	{
		char *ip = fmt("%s/.PKGINFO", pkgdir), *mp = fmt("%s/.MANIFEST", pkgdir);
		struct buf m = { 0 };
		write_atomic(ip, b.s, b.len);
		manifest_text(&m, p);
		write_atomic(mp, m.s ? m.s : "", m.len);
		chmod(ip, 0644);
		chmod(mp, 0644);
		free(ip);
		free(mp);
		free(m.s);
	}
	out = fmt("%s/%s-%s-%s.bpk", outdir, p->name, p->version, p->release);
	tmpout = fmt("%s.tmp", out);
	epoch_arg = fmt("--mtime=@%lld", sde && *sde ? atoll(sde) : (long long)time(NULL));
	{
		char *a[] = { "tar", "-cf", tmpout, "--owner=0", "--group=0", epoch_arg, "-C", pkgdir, ".", NULL };
		if (run(a, NULL)) {
			unlink(tmpout);
			rm_rf(work);
			die("%s: cannot write the package", out);
		}
	}
	if (rename(tmpout, out) < 0)
		die("%s: %s", out, strerror(errno));
	rm_rf(work);
	printf("%s\n", out);
	free(b.s);
	free(vars);
	free(srcs);
	free(sums);
	free_words(srcv, nsrc);
	free_words(sumv, nsum);
	free_pkg(p);
	free(out);
	free(tmpout);
	free(epoch_arg);
	free(recipe);
	free(work);
	free(src);
	free(pkgdir);
	free(vars_path);
	return 0;
}

static void usage(void)
{
	dprintf(2, "usage: bpk [-r root] [-f] [-v] command [args]\n"
		   "  build [-o dir] recipe-dir   build a package from a recipe\n"
		   "  install file.bpk...         install or upgrade packages\n"
		   "  remove name...              remove packages\n"
		   "  list                        list installed packages\n"
		   "  info name...                show package details\n"
		   "  files name...               list the files of packages\n"
		   "  owner path...               find the package owning a file\n"
		   "  check [name...]             verify installed files\n");
	exit(2);
}

int main(int argc, char **argv)
{
	int i = 1;
	const char *cmd;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-r") && i + 1 < argc) {
			char *r = argv[++i];
			size_t l = strlen(r);
			while (l > 0 && r[l - 1] == '/')
				r[--l] = 0;
			root = r;
		} else if (!strcmp(argv[i], "-f"))
			force = 1;
		else if (!strcmp(argv[i], "-v"))
			verbose = 1;
		else
			usage();
	}
	if (i >= argc)
		usage();
	cmd = argv[i++];
	argc -= i;
	argv += i;
	umask(022);
	if (strcmp(cmd, "build")) {
		char *j = journal_path();
		struct stat st;
		if (lstat(j, &st) == 0) {
			setup_db();
			recover();
		}
		free(j);
	}
	if (!strcmp(cmd, "build"))
		return cmd_build(argc, argv);
	if (!strcmp(cmd, "install"))
		return cmd_install(argc, argv);
	if (!strcmp(cmd, "remove"))
		return cmd_remove(argc, argv);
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
