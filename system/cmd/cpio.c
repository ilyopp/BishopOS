#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

struct entry {
	unsigned long ino, mode, uid, gid, links, mtime, size, dev, rdev;
	char *name;
};

struct link {
	unsigned long dev, ino, id;
	char *name;
};

struct folder {
	char *name;
	struct entry e;
};

static struct link *links;
static struct folder *folders;
static size_t nlinks, lcap, nfolders, fcap;
static unsigned long long moved;
static unsigned long serial;
static int old, make_dirs, keep_time, force, verbose, quiet, zero, status;
static long owner = -1, group = -1;
static FILE *archive;
static const char *progname = "cpio";

static void fatal(const char *what, const char *why)
{
	fflush(stdout);
	fprintf(stderr, "%s: %s: %s\n", progname, what, why);
	exit(2);
}

static void problem(const char *what, const char *why)
{
	fflush(stdout);
	fprintf(stderr, "%s: %s: %s\n", progname, what, why);
	status = 1;
}

static void *need(void *p)
{
	if (!p)
		fatal("memory", "exhausted");
	return p;
}

static void put(const void *p, size_t n)
{
	if (n && fwrite(p, 1, n, archive) != n)
		fatal("write error", strerror(errno));
	moved += n;
}

static void take(void *p, size_t n)
{
	if (n && fread(p, 1, n, archive) != n)
		fatal("archive", ferror(archive) ? strerror(errno) : "premature end");
	moved += n;
}

static void pad_out(int unit)
{
	static const char none[512];
	put(none, (unit - moved % unit) % unit);
}

static void pad_in(void)
{
	char none[4];
	if (!old)
		take(none, (4 - moved % 4) % 4);
}

static struct link *known(unsigned long dev, unsigned long ino)
{
	for (size_t i = 0; i < nlinks; i++)
		if (links[i].dev == dev && links[i].ino == ino)
			return &links[i];
	return NULL;
}

static struct link *remember(unsigned long dev, unsigned long ino, const char *name)
{
	if (nlinks == lcap)
		links = need(realloc(links, (lcap = lcap * 2 + 32) * sizeof *links));
	links[nlinks].dev = dev;
	links[nlinks].ino = ino;
	links[nlinks].id = ++serial;
	links[nlinks].name = need(strdup(name));
	return &links[nlinks++];
}

static void header(const struct entry *e)
{
	char h[128];
	size_t n = strlen(e->name) + 1;
	if (old) {
		if (e->ino > 0777777 || e->uid > 0777777 || e->gid > 0777777 || e->size > 077777777777UL || n > 0777777)
			fatal(e->name, "does not fit the odc format");
		snprintf(h, sizeof h, "070707%06lo%06lo%06lo%06lo%06lo%06lo%06lo%011lo%06lo%011lo", 0UL, e->ino, e->mode,
			e->uid, e->gid, e->links, (unsigned long)(major(e->rdev) << 8 | minor(e->rdev)), e->mtime, (unsigned long)n, e->size);
	} else {
		if (e->size > 0xffffffffUL)
			fatal(e->name, "too large for a cpio archive");
		snprintf(h, sizeof h, "070701%08lX%08lX%08lX%08lX%08lX%08lX%08lX%08X%08X%08X%08X%08lX%08X", e->ino, e->mode,
			e->uid, e->gid, e->links, e->mtime & 0xffffffff, e->size, 0, 0, (unsigned)major(e->rdev),
			(unsigned)minor(e->rdev), (unsigned long)n, 0);
	}
	put(h, strlen(h));
	put(e->name, n);
	if (!old)
		pad_out(4);
}

static void store(char *path)
{
	struct entry e = { 0 };
	struct stat st;
	struct link *l = NULL;
	char target[4096], buf[65536];
	int fd = -1;
	if (lstat(path, &st)) {
		problem(path, strerror(errno));
		return;
	}
	if (S_ISSOCK(st.st_mode)) {
		problem(path, "socket skipped");
		return;
	}
	if (S_ISREG(st.st_mode)) {
		fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
			problem(path, strerror(errno));
			if (fd >= 0)
				close(fd);
			return;
		}
		if (st.st_nlink > 1 && !(l = known(st.st_dev, st.st_ino)))
			l = remember(st.st_dev, st.st_ino, path);
	}
	e.name = path;
	while (e.name[0] == '.' && e.name[1] == '/' && e.name[2])
		for (e.name += 2; *e.name == '/' && e.name[1];)
			e.name++;
	e.ino = l ? l->id : ++serial;
	e.mode = st.st_mode;
	e.uid = owner >= 0 ? (unsigned long)owner : st.st_uid;
	e.gid = group >= 0 ? (unsigned long)group : st.st_gid;
	e.links = S_ISREG(st.st_mode) ? st.st_nlink : 1;
	e.mtime = st.st_mtime;
	if (S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode))
		e.rdev = st.st_rdev;
	if (S_ISLNK(st.st_mode)) {
		ssize_t n = readlink(path, target, sizeof target);
		if (n < 0 || n == sizeof target) {
			problem(path, n < 0 ? strerror(errno) : "link too long");
			return;
		}
		e.size = n;
	} else if (fd >= 0) {
		e.size = st.st_size;
	}
	header(&e);
	if (S_ISLNK(st.st_mode))
		put(target, e.size);
	for (unsigned long left = fd >= 0 ? e.size : 0; left;) {
		ssize_t n = read(fd, buf, left < sizeof buf ? left : sizeof buf);
		if (n <= 0) {
			problem(path, n ? strerror(errno) : "shrank while being read, filled with zeros");
			memset(buf, 0, sizeof buf);
			n = left < sizeof buf ? left : sizeof buf;
		}
		put(buf, n);
		left -= n;
	}
	if (fd >= 0)
		close(fd);
	if (!old)
		pad_out(4);
	if (verbose)
		fprintf(stderr, "%s\n", path);
}

static void create(void)
{
	struct entry end = { 0 };
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	int stop = zero ? 0 : '\n';
	while ((n = getdelim(&line, &cap, stop, stdin)) > 0) {
		if (line[n - 1] == stop)
			line[n - 1] = 0;
		if (*line)
			store(line);
	}
	end.name = "TRAILER!!!";
	end.links = 1;
	header(&end);
	pad_out(512);
	if (fflush(archive))
		fatal("write error", strerror(errno));
}

static unsigned long field(const char *p, int width, int base)
{
	char s[16], *end;
	unsigned long n;
	memcpy(s, p, width);
	s[width] = 0;
	n = strtoul(s, &end, base);
	if (*end || *s == '-' || *s == '+' || *s == ' ')
		fatal("archive", "damaged header");
	return n;
}

static int next(struct entry *e)
{
	static char *name;
	char h[110];
	unsigned long n;
	take(h, 6);
	memset(e, 0, sizeof *e);
	old = !memcmp(h, "070707", 6);
	if (old) {
		take(h + 6, 70);
		e->dev = field(h + 6, 6, 8);
		e->ino = field(h + 12, 6, 8);
		e->mode = field(h + 18, 6, 8);
		e->uid = field(h + 24, 6, 8);
		e->gid = field(h + 30, 6, 8);
		e->links = field(h + 36, 6, 8);
		n = field(h + 42, 6, 8);
		e->rdev = makedev(n >> 8, n & 255);
		e->mtime = field(h + 48, 11, 8);
		n = field(h + 59, 6, 8);
		e->size = field(h + 65, 11, 8);
	} else if (!memcmp(h, "070701", 6) || !memcmp(h, "070702", 6)) {
		take(h + 6, 104);
		e->ino = field(h + 6, 8, 16);
		e->mode = field(h + 14, 8, 16);
		e->uid = field(h + 22, 8, 16);
		e->gid = field(h + 30, 8, 16);
		e->links = field(h + 38, 8, 16);
		e->mtime = field(h + 46, 8, 16);
		e->size = field(h + 54, 8, 16);
		e->dev = makedev(field(h + 62, 8, 16), field(h + 70, 8, 16));
		e->rdev = makedev(field(h + 78, 8, 16), field(h + 86, 8, 16));
		n = field(h + 94, 8, 16);
	} else {
		fatal("archive", "not a newc or odc cpio archive");
		return 0;
	}
	if (!n || n > 65536)
		fatal("archive", "damaged header");
	name = need(realloc(name, n));
	take(name, n);
	if (name[n - 1])
		fatal("archive", "damaged header");
	e->name = name;
	pad_in();
	return strcmp(name, "TRAILER!!!") != 0;
}

static void skip(unsigned long n)
{
	char buf[65536];
	while (n) {
		size_t k = n < sizeof buf ? n : sizeof buf;
		take(buf, k);
		n -= k;
	}
	pad_in();
}

static int path_ok(char *name)
{
	struct stat st;
	for (char *p = name;;) {
		char *slash = strchr(p, '/');
		size_t n = slash ? (size_t)(slash - p) : strlen(p);
		if (n == 2 && !memcmp(p, "..", 2)) {
			problem(name, "name contains '..', skipped");
			return 0;
		}
		if (!slash)
			return 1;
		*slash = 0;
		if (lstat(name, &st)) {
			if (errno != ENOENT || !make_dirs || mkdir(name, 0777)) {
				problem(name, strerror(errno));
				return 0;
			}
		} else if (!S_ISDIR(st.st_mode)) {
			problem(name, "not a directory, its content is skipped");
			return 0;
		}
		*slash = '/';
		p = slash + 1;
	}
}

static void finish(const char *name, const struct entry *e)
{
	struct timespec t[2] = { { 0, UTIME_NOW }, { e->mtime, 0 } };
	int link = S_ISLNK(e->mode), mine = geteuid() == 0;
	if (mine && lchown(name, e->uid, e->gid))
		problem(name, strerror(errno));
	if (!link && chmod(name, e->mode & 07777))
		problem(name, strerror(errno));
	if (keep_time)
		utimensat(AT_FDCWD, name, t, AT_SYMLINK_NOFOLLOW);
}

static void content(const char *name, struct entry *e, int fd)
{
	char buf[65536];
	int bad = 0;
	while (e->size) {
		size_t k = e->size < sizeof buf ? e->size : sizeof buf;
		take(buf, k);
		for (size_t done = 0; !bad && done < k;) {
			ssize_t n = write(fd, buf + done, k - done);
			if (n < 0) {
				problem(name, strerror(errno));
				bad = 1;
				break;
			}
			done += n;
		}
		e->size -= k;
	}
	pad_in();
}

static void extract(struct entry *e)
{
	char *name = e->name;
	struct stat st;
	int exists, fd;
	while (*name == '/')
		name++;
	for (size_t n = strlen(name); n > 1 && name[n - 1] == '/'; n--)
		name[n - 1] = 0;
	if (!*name || !path_ok(name)) {
		skip(e->size);
		return;
	}
	exists = !lstat(name, &st);
	if (S_ISDIR(e->mode)) {
		skip(e->size);
		if (!(exists && S_ISDIR(st.st_mode)) && mkdir(name, 0700)) {
			problem(name, strerror(errno));
			return;
		}
		if (nfolders == fcap)
			folders = need(realloc(folders, (fcap = fcap * 2 + 32) * sizeof *folders));
		folders[nfolders].name = need(strdup(name));
		folders[nfolders++].e = *e;
		return;
	}
	if (S_ISREG(e->mode) && e->links > 1) {
		struct link *l = known(e->dev, e->ino);
		if (l && strcmp(l->name, name)) {
			if ((exists && unlink(name)) || link(l->name, name)) {
				problem(name, strerror(errno));
				skip(e->size);
				return;
			}
			if (!e->size)
				return;
			fd = open(name, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC);
			if (fd < 0) {
				problem(name, strerror(errno));
				skip(e->size);
				return;
			}
			content(name, e, fd);
			close(fd);
			finish(name, e);
			return;
		}
	}
	if (exists) {
		if (!force && (unsigned long)st.st_mtime >= e->mtime) {
			problem(name, "not replaced, the existing one is as recent (use -u)");
			skip(e->size);
			return;
		}
		if (S_ISDIR(st.st_mode) || unlink(name)) {
			problem(name, S_ISDIR(st.st_mode) ? "is a directory" : strerror(errno));
			skip(e->size);
			return;
		}
	}
	if (S_ISREG(e->mode)) {
		fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		if (fd < 0) {
			problem(name, strerror(errno));
			skip(e->size);
			return;
		}
		content(name, e, fd);
		if (close(fd))
			problem(name, strerror(errno));
		if (e->links > 1)
			remember(e->dev, e->ino, name);
	} else if (S_ISLNK(e->mode)) {
		char target[4097];
		if (!e->size || e->size > 4096)
			fatal(name, "invalid link");
		take(target, e->size);
		target[e->size] = 0;
		pad_in();
		if (symlink(target, name)) {
			problem(name, strerror(errno));
			return;
		}
	} else {
		skip(e->size);
		if (mknod(name, e->mode & (S_IFMT | 0600), e->rdev)) {
			problem(name, strerror(errno));
			return;
		}
	}
	finish(name, e);
}

static void list(struct entry *e)
{
	char target[4097] = "", mode[11] = "?rwxrwxrwx", date[32];
	time_t t = e->mtime;
	if (verbose) {
		static const char kinds[] = "?pc?d?b?-?l?s???";
		if (S_ISLNK(e->mode) && e->size <= 4096) {
			take(target, e->size);
			target[e->size] = 0;
			pad_in();
		}
		mode[0] = kinds[e->mode >> 12 & 15];
		for (int i = 0; i < 9; i++)
			if (!(e->mode & (0400 >> i)))
				mode[i + 1] = '-';
		if (e->mode & 04000)
			mode[3] = mode[3] == 'x' ? 's' : 'S';
		if (e->mode & 02000)
			mode[6] = mode[6] == 'x' ? 's' : 'S';
		if (e->mode & 01000)
			mode[9] = mode[9] == 'x' ? 't' : 'T';
		strftime(date, sizeof date, "%Y-%m-%d %H:%M", localtime(&t));
		printf("%s %3lu %5lu %5lu %9lu %s ", mode, e->links, e->uid, e->gid, e->size, date);
	}
	for (char *p = e->name; *p; p++)
		putchar((unsigned char)*p < ' ' || *p == 127 ? '?' : *p);
	if (*target)
		printf(" -> %s", target);
	putchar('\n');
	if (!*target)
		skip(e->size);
}

static void ids(char *s)
{
	char *end = s + (*s == '+');
	if (*end != ':')
		owner = strtol(end, &end, 10);
	if (*end == ':') {
		end++;
		end += *end == '+';
		if (*end)
			group = strtol(end, &end, 10);
	}
	if (*end || owner > 0xffffffffL || group > 0xffffffffL)
		fatal(s, "expected UID:GID numbers");
}

int main(int argc, char **argv)
{
	const char *file = NULL;
	int c, mode = 0, n = 1, ends[2], done;
	pid_t child = 0;
	struct entry e;
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "--quiet"))
			quiet = 1;
		else
			argv[n++] = argv[i];
	argv[argc = n] = NULL;
	while ((c = getopt(argc, argv, "0F:H:R:cdimoptuv")) != -1)
		switch (c) {
		case '0': zero = 1; break;
		case 'F': file = optarg; break;
		case 'H':
			if (strcmp(optarg, "newc") && strcmp(optarg, "odc"))
				fatal(optarg, "unknown format (newc or odc)");
			old = !strcmp(optarg, "odc");
			break;
		case 'R': ids(optarg); break;
		case 'c': old = 1; break;
		case 'd': make_dirs = 1; break;
		case 'i': mode = mode ? mode : 'i'; break;
		case 'm': keep_time = 1; break;
		case 'o': mode = 'o'; break;
		case 'p': mode = 'p'; break;
		case 't': mode = 't'; break;
		case 'u': force = 1; break;
		case 'v': verbose = 1; break;
		default: goto usage;
		}
	if (!mode || (mode == 'o' && optind < argc) || (mode == 'p' && (optind + 1 != argc || file)))
		goto usage;
	if (mode == 'p') {
		if (pipe(ends) < 0 || (child = fork()) < 0)
			fatal("cpio", strerror(errno));
		if (!child) {
			close(ends[0]);
			if (!(archive = fdopen(ends[1], "w")))
				fatal("cpio", strerror(errno));
			old = verbose = 0;
			create();
			_exit(fflush(archive) ? 2 : status);
		}
		close(ends[1]);
		if (chdir(argv[optind]) < 0)
			fatal(argv[optind], strerror(errno));
		optind = argc;
	}
	archive = mode == 'p' ? fdopen(ends[0], "r") : file ? fopen(file, mode == 'o' ? "w" : "r") : mode == 'o' ? stdout : stdin;
	if (!archive)
		fatal(file, strerror(errno));
	if (mode == 'o')
		create();
	else {
		while (next(&e)) {
			int wanted = optind == argc;
			for (int i = optind; i < argc && !wanted; i++)
				wanted = !fnmatch(argv[i], e.name, 0);
			if (!wanted) {
				skip(e.size);
			} else if (mode == 't') {
				list(&e);
			} else {
				if (verbose)
					fprintf(stderr, "%s\n", e.name);
				extract(&e);
			}
		}
		while (nfolders) {
			nfolders--;
			if (path_ok(folders[nfolders].name))
				finish(folders[nfolders].name, &folders[nfolders].e);
		}
	}
	if (child && (waitpid(child, &done, 0) < 0 || !WIFEXITED(done) || WEXITSTATUS(done)))
		status = 2;
	if (fflush(stdout))
		status = 2;
	if (!quiet)
		fprintf(stderr, "%llu blocks\n", (moved + 511) / 512);
	return status;
usage:
	fprintf(stderr, "usage: cpio -o [-0cv] [-H newc|odc] [-R UID:GID] [-F FILE] < NAMES\n"
		"       cpio -i [-dmuv] [-F FILE] [PATTERN...]\n       cpio -t [-v] [-F FILE] [PATTERN...]\n"
		"       cpio -p [-0dmuv] [-R UID:GID] DIR < NAMES\n");
	return 2;
}
