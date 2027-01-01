#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *prog = "ar";
static int status, verbose, keep_time;
static const char *partial;

static void die(const char *a, const char *b)
{
	fflush(stdout);
	if (partial)
		unlink(partial);
	if (b)
		dprintf(2, "%s: %s: %s\n", prog, a, b);
	else
		dprintf(2, "%s: %s\n", prog, a);
	exit(1);
}

static size_t read_full(int fd, void *buf, size_t n)
{
	size_t got = 0;
	while (got < n) {
		ssize_t r = read(fd, (char *)buf + got, n - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			die(strerror(errno), "read error");
		if (!r)
			break;
		got += r;
	}
	return got;
}

static void write_full(int fd, const void *buf, size_t n)
{
	while (n) {
		ssize_t w = write(fd, buf, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			die(strerror(errno), "write error");
		buf = (const char *)buf + w;
		n -= w;
	}
}

static unsigned long long field(const char *p, int len, int base, const char *arch)
{
	char tmp[24];
	char *end;
	unsigned long long v;
	int n = len;
	while (n > 0 && p[n - 1] == ' ')
		n--;
	memcpy(tmp, p, n);
	tmp[n] = 0;
	if (!n)
		return 0;
	errno = 0;
	v = strtoull(tmp, &end, base);
	if (*end || errno)
		die("malformed archive", arch);
	return v;
}

static void copy_out(int in, int out, unsigned long long size, const char *arch)
{
	char buf[65536];
	while (size) {
		size_t c = size > sizeof buf ? sizeof buf : size;
		if (read_full(in, buf, c) != c)
			die("malformed archive", arch);
		if (out >= 0)
			write_full(out, buf, c);
		size -= c;
	}
}

static void skip_member(int fd, unsigned long long size, unsigned long long skip, const char *arch)
{
	char pad;
	copy_out(fd, -1, size, arch);
	if ((size + skip) & 1)
		read_full(fd, &pad, 1);
}

static void list_long(const char *name, unsigned mode, unsigned long long uid, unsigned long long gid,
		      unsigned long long size, long long mtime)
{
	char perm[10], date[32];
	time_t t = mtime;
	int i;
	for (i = 0; i < 9; i++)
		perm[i] = mode & (0400 >> i) ? "rwxrwxrwx"[i] : '-';
	perm[9] = 0;
	if (mode & 04000)
		perm[2] = mode & 0100 ? 's' : 'S';
	if (mode & 02000)
		perm[5] = mode & 010 ? 's' : 'S';
	if (mode & 01000)
		perm[8] = mode & 01 ? 't' : 'T';
	strftime(date, sizeof date, "%b %e %H:%M %Y", localtime(&t));
	printf("%s %llu/%llu %6llu %s %s\n", perm, uid, gid, size, date, name);
}

static int safe_name(const char *n)
{
	return *n && !strchr(n, '/') && strcmp(n, ".") && strcmp(n, "..");
}

struct member {
	char name[256];
	unsigned long long size, uid, gid, in_name;
	long long mtime;
	unsigned mode;
};

static const char *archive;
static char *long_names;
static unsigned long long long_size;

static void malformed(void)
{
	die("malformed archive", archive);
}

static char read_options(const char *s)
{
	char op = 0;
	for (s += *s == '-'; *s; s++) {
		if (*s == 't' || *s == 'x' || *s == 'p') {
			if (op)
				die("two different operation options specified", NULL);
			op = *s;
		} else if (*s == 'v') {
			verbose = 1;
		} else if (*s == 'o') {
			keep_time = 1;
		} else if (strchr("rqdmcsuD", *s)) {
			dprintf(2, "%s: only t, x and p are supported\n", prog);
			exit(1);
		} else {
			dprintf(2, "%s: invalid option -- '%c'\n", prog, *s);
			exit(1);
		}
	}
	if (!op)
		die("no operation specified", NULL);
	return op;
}

static void read_long_names(int fd, unsigned long long size)
{
	free(long_names);
	if (size > 1 << 24)
		malformed();
	long_names = malloc(size + 1);
	if (!long_names || read_full(fd, long_names, size) != size)
		malformed();
	long_names[size] = 0;
	long_size = size;
	if (size & 1)
		copy_out(fd, -1, 1, archive);
}

static void full_name(int fd, struct member *m)
{
	size_t n;
	if (m->name[0] == '/' && m->name[1] >= '0' && m->name[1] <= '9') {
		unsigned long long at = strtoull(m->name + 1, NULL, 10);
		if (!long_names || at >= long_size)
			malformed();
		n = strcspn(long_names + at, "\n");
		if (n >= sizeof m->name)
			malformed();
		memcpy(m->name, long_names + at, n);
		m->name[n] = 0;
	} else if (!strncmp(m->name, "#1/", 3)) {
		m->in_name = strtoull(m->name + 3, NULL, 10);
		if (m->in_name >= sizeof m->name || m->in_name > m->size || read_full(fd, m->name, m->in_name) != m->in_name)
			malformed();
		m->name[m->in_name] = 0;
		m->size -= m->in_name;
	}
	n = strlen(m->name);
	if (n && m->name[n - 1] == '/')
		m->name[n - 1] = 0;
}

static int next_member(int fd, struct member *m)
{
	char h[60];
	size_t got, n;
	while ((got = read_full(fd, h, 60))) {
		if (got != 60 || h[58] != '`' || h[59] != '\n')
			malformed();
		memset(m, 0, sizeof *m);
		m->size = field(h + 48, 10, 10, archive);
		if (m->size > 1ull << 62)
			malformed();
		m->mtime = field(h + 16, 12, 10, archive);
		m->uid = field(h + 28, 6, 10, archive);
		m->gid = field(h + 34, 6, 10, archive);
		m->mode = field(h + 40, 8, 8, archive);
		memcpy(m->name, h, 16);
		for (n = 16; n && m->name[n - 1] == ' '; n--)
			m->name[n - 1] = 0;
		if (!strcmp(m->name, "//")) {
			read_long_names(fd, m->size);
		} else if (!strcmp(m->name, "/") || !strcmp(m->name, "/SYM64/") || !strcmp(m->name, "__.SYMDEF") ||
			   !strcmp(m->name, "__.SYMDEF SORTED")) {
			skip_member(fd, m->size, 0, archive);
		} else {
			full_name(fd, m);
			return 1;
		}
	}
	return 0;
}

static void extract(int fd, const struct member *m)
{
	int out;
	if (!safe_name(m->name)) {
		dprintf(2, "%s: %s: illegal output pathname for archive member, skipping\n", prog, m->name);
		status = 1;
		copy_out(fd, -1, m->size, archive);
		return;
	}
	if (verbose)
		printf("x - %s\n", m->name);
	unlink(m->name);
	out = open(m->name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0)
		die(m->name, strerror(errno));
	partial = m->name;
	copy_out(fd, out, m->size, archive);
	partial = NULL;
	fchmod(out, m->mode & 0777);
	if (keep_time) {
		struct timespec times[2] = { { m->mtime, 0 }, { m->mtime, 0 } };
		utimensat(out, NULL, times, 0);
	}
	if (close(out) < 0)
		die(m->name, strerror(errno));
}

static void handle(int fd, char op, const struct member *m)
{
	if (op == 'x') {
		extract(fd, m);
		return;
	}
	if (op == 'p') {
		if (verbose)
			printf("\n<%s>\n\n", m->name);
		fflush(stdout);
	} else if (verbose) {
		list_long(m->name, m->mode, m->uid, m->gid, m->size, m->mtime);
	} else {
		printf("%s\n", m->name);
	}
	copy_out(fd, op == 'p' ? 1 : -1, m->size, archive);
}

static int asked(const char *name, char **names, int n)
{
	int i;
	for (i = 0; i < n; i++)
		if (names[i] && !strcmp(names[i], name)) {
			names[i] = NULL;
			return 1;
		}
	return !n;
}

int main(int argc, char **argv)
{
	struct member m;
	char magic[8], op;
	int fd, i;
	if (argc < 3) {
		dprintf(2, "usage: %s {t|x|p}[vo] archive [member...]\n", prog);
		return 1;
	}
	op = read_options(argv[1]);
	archive = argv[2];
	fd = open(archive, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		die(archive, strerror(errno));
	if (read_full(fd, magic, 8) != 8 || memcmp(magic, "!<arch>\n", 8))
		die(archive, "file format not recognized");
	while (next_member(fd, &m)) {
		if (asked(m.name, argv + 3, argc - 3))
			handle(fd, op, &m);
		else
			copy_out(fd, -1, m.size, archive);
		if ((m.size + m.in_name) & 1)
			read_full(fd, magic, 1);
	}
	for (i = 3; i < argc; i++)
		if (argv[i])
			dprintf(2, "no entry %s in archive\n", argv[i]);
	fflush(stdout);
	return status;
}
