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

int main(int argc, char **argv)
{
	const char *ops, *arch;
	char op = 0, magic[8], *longnames = NULL, *found;
	unsigned long long nlong = 0;
	int fd, i, nmem;
	if (argc < 3) {
		dprintf(2, "usage: %s {t|x|p}[vo] archive [member...]\n", prog);
		return 1;
	}
	ops = argv[1];
	if (*ops == '-')
		ops++;
	for (; *ops; ops++) {
		if (*ops == 't' || *ops == 'x' || *ops == 'p') {
			if (op)
				die("two different operation options specified", NULL);
			op = *ops;
		} else if (*ops == 'v') {
			verbose = 1;
		} else if (*ops == 'o') {
			keep_time = 1;
		} else if (strchr("rqdmcsuD", *ops)) {
			dprintf(2, "%s: only t, x and p are supported\n", prog);
			return 1;
		} else {
			dprintf(2, "%s: invalid option -- '%c'\n", prog, *ops);
			return 1;
		}
	}
	if (!op)
		die("no operation specified", NULL);
	arch = argv[2];
	nmem = argc - 3;
	found = calloc(nmem + 1, 1);
	fd = open(arch, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		die(arch, strerror(errno));
	if (read_full(fd, magic, 8) != 8 || memcmp(magic, "!<arch>\n", 8))
		die(arch, "file format not recognized");
	for (;;) {
		char h[60], name[256];
		unsigned long long size, uid, gid, skip = 0;
		long long mtime;
		unsigned mode;
		size_t got = read_full(fd, h, 60), nl;
		int want = !nmem;
		if (!got)
			break;
		if (got != 60 || h[58] != '`' || h[59] != '\n')
			die("malformed archive", arch);
		size = field(h + 48, 10, 10, arch);
		if (size > 1ull << 62)
			die("malformed archive", arch);
		mtime = field(h + 16, 12, 10, arch);
		uid = field(h + 28, 6, 10, arch);
		gid = field(h + 34, 6, 10, arch);
		mode = field(h + 40, 8, 8, arch);
		memcpy(name, h, 16);
		nl = 16;
		while (nl && name[nl - 1] == ' ')
			nl--;
		name[nl] = 0;
		if (!strcmp(name, "//")) {
			free(longnames);
			if (size > 1 << 24)
				die("malformed archive", arch);
			longnames = malloc(size + 1);
			if (!longnames || read_full(fd, longnames, size) != size)
				die("malformed archive", arch);
			longnames[size] = 0;
			nlong = size;
			if (size & 1)
				copy_out(fd, -1, 1, arch);
			continue;
		}
		if (!strcmp(name, "/") || !strcmp(name, "/SYM64/") || !strcmp(name, "__.SYMDEF") ||
		    !strcmp(name, "__.SYMDEF SORTED")) {
			copy_out(fd, -1, size + (size & 1), arch);
			continue;
		}
		if (name[0] == '/' && name[1] >= '0' && name[1] <= '9') {
			unsigned long long off = strtoull(name + 1, NULL, 10);
			char *e;
			if (!longnames || off >= nlong)
				die("malformed archive", arch);
			e = strchr(longnames + off, '\n');
			nl = e ? (size_t)(e - longnames - off) : strlen(longnames + off);
			if (nl >= sizeof name)
				die("malformed archive", arch);
			memcpy(name, longnames + off, nl);
			name[nl] = 0;
		} else if (!strncmp(name, "#1/", 3)) {
			skip = strtoull(name + 3, NULL, 10);
			if (skip >= sizeof name || skip > size || read_full(fd, name, skip) != skip)
				die("malformed archive", arch);
			name[skip] = 0;
			size -= skip;
		}
		nl = strlen(name);
		if (nl && name[nl - 1] == '/')
			name[--nl] = 0;
		for (i = 0; i < nmem; i++)
			if (!found[i] && !strcmp(argv[3 + i], name)) {
				found[i] = 1;
				want = 1;
				break;
			}
		if (!want) {
			skip_member(fd, size, skip, arch);
			continue;
		}
		if (op == 't') {
			if (verbose)
				list_long(name, mode, uid, gid, size, mtime);
			else
				printf("%s\n", name);
			copy_out(fd, -1, size, arch);
		} else if (op == 'p') {
			if (verbose)
				printf("\n<%s>\n\n", name);
			fflush(stdout);
			copy_out(fd, 1, size, arch);
		} else {
			int out;
			if (!safe_name(name)) {
				dprintf(2, "%s: %s: illegal output pathname for archive member, skipping\n", prog, name);
				status = 1;
				skip_member(fd, size, skip, arch);
				continue;
			}
			if (verbose)
				printf("x - %s\n", name);
			unlink(name);
			out = open(name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
			if (out < 0)
				die(name, strerror(errno));
			partial = name;
			copy_out(fd, out, size, arch);
			partial = NULL;
			fchmod(out, mode & 0777);
			if (keep_time) {
				struct timespec ts[2];
				ts[0].tv_sec = ts[1].tv_sec = mtime;
				ts[0].tv_nsec = ts[1].tv_nsec = 0;
				utimensat(out, NULL, ts, 0);
			}
			if (close(out) < 0)
				die(name, strerror(errno));
		}
		if ((size + skip) & 1) {
			char pad;
			read_full(fd, &pad, 1);
		}
	}
	for (i = 0; i < nmem; i++)
		if (!found[i]) {
			dprintf(2, "no entry %s in archive\n", argv[3 + i]);
		}
	fflush(stdout);
	return status;
}
