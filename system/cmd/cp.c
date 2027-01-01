#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int recursive, preserve, nofollow = -1, force, verbose, noclobber, interactive;
static const char *top_src, *top_dst;
static unsigned long top_dev, top_ino;

static int fail(const char *what, const char *path)
{
	dprintf(2, "cp: %s '%s': %s\n", what, path, strerror(errno));
	return 1;
}

static int confirm(const char *path)
{
	char c, first = 0;
	int n = 0;
	dprintf(2, "cp: overwrite '%s'? ", path);
	while (read(0, &c, 1) == 1 && c != '\n')
		if (!n++)
			first = c;
	return first == 'y' || first == 'Y';
}

static void keep_attrs(int fd, const char *path, struct stat *st)
{
	struct timespec ts[2];
	ts[0].tv_sec = st->st_atime;
	ts[0].tv_nsec = st->st_atime_nsec;
	ts[1].tv_sec = st->st_mtime;
	ts[1].tv_nsec = st->st_mtime_nsec;
	if (fd >= 0) {
		fchown(fd, st->st_uid, st->st_gid);
		fchmod(fd, st->st_mode & 07777);
	} else if (!S_ISLNK(st->st_mode))
		chmod(path, st->st_mode & 07777);
	utimensat(AT_FDCWD, path, ts, S_ISLNK(st->st_mode) ? AT_SYMLINK_NOFOLLOW : 0);
}

static int copy_data(int in, int out, const char *src, const char *dst)
{
	char buf[65536];
	ssize_t n, w, off;
	while ((n = read(in, buf, sizeof buf)) > 0) {
		for (off = 0; off < n; off += w) {
			w = write(out, buf + off, n - off);
			if (w < 0 && errno == EINTR) {
				w = 0;
				continue;
			}
			if (w <= 0)
				return fail("error writing", dst);
		}
	}
	return n < 0 ? fail("error reading", src) : 0;
}

static int copy_file(const char *src, const char *dst, struct stat *st, int exists)
{
	int in, out, ret;
	in = open(src, O_RDONLY);
	if (in < 0)
		return fail("cannot open", src);
	out = exists ? open(dst, O_WRONLY | O_TRUNC) : -1;
	if (out < 0 && exists && force && unlink(dst) == 0)
		exists = 0;
	if (!exists)
		out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, st->st_mode & 0777);
	if (out < 0) {
		close(in);
		return fail("cannot create regular file", dst);
	}
	ret = copy_data(in, out, src, dst);
	if (preserve)
		keep_attrs(out, dst, st);
	close(in);
	if (close(out) < 0 && !ret)
		ret = fail("error writing", dst);
	return ret;
}

static int copy(const char *src, const char *dst);

static int copy_dir(const char *src, const char *dst, struct stat *st, int exists)
{
	struct stat dst_st;
	struct dirent *e;
	char s[4096], d[4096];
	DIR *dir;
	int ret = 0;
	if (!exists && mkdir(dst, (st->st_mode & 07777) | 0700) < 0)
		return fail("cannot create directory", dst);
	if (stat(dst, &dst_st) < 0)
		return fail("cannot stat", dst);
	if (!top_ino) {
		top_dev = dst_st.st_dev;
		top_ino = dst_st.st_ino;
	}
	dir = opendir(src);
	if (!dir)
		return fail("cannot access", src);
	while ((e = readdir(dir))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (snprintf(s, sizeof s, "%s/%s", src, e->d_name) >= (int)sizeof s ||
		    snprintf(d, sizeof d, "%s/%s", dst, e->d_name) >= (int)sizeof d) {
			dprintf(2, "cp: '%s/%s': File name too long\n", src, e->d_name);
			ret = 1;
			continue;
		}
		ret |= copy(s, d);
	}
	closedir(dir);
	if (preserve)
		keep_attrs(-1, dst, st);
	else if (!exists)
		chmod(dst, st->st_mode & 07777 & ~umask(umask(0)));
	return ret;
}

static int copy(const char *src, const char *dst)
{
	struct stat st, dst_st;
	char target[4096];
	ssize_t n;
	int exists, r;
	r = nofollow ? lstat(src, &st) : stat(src, &st);
	if (r < 0)
		return fail("cannot stat", src);
	if (S_ISDIR(st.st_mode) && top_ino && st.st_dev == top_dev && st.st_ino == top_ino) {
		dprintf(2, "cp: cannot copy a directory, '%s', into itself, '%s'\n", top_src, top_dst);
		return 1;
	}
	exists = lstat(dst, &dst_st) == 0;
	if (exists && S_ISLNK(dst_st.st_mode) && !S_ISLNK(st.st_mode))
		stat(dst, &dst_st);
	if (exists && dst_st.st_dev == st.st_dev && dst_st.st_ino == st.st_ino && !S_ISDIR(st.st_mode)) {
		dprintf(2, "cp: '%s' and '%s' are the same file\n", src, dst);
		return 1;
	}
	if (S_ISDIR(st.st_mode)) {
		if (!recursive) {
			dprintf(2, "cp: -r not specified; omitting directory '%s'\n", src);
			return 1;
		}
		if (exists && !S_ISDIR(dst_st.st_mode)) {
			dprintf(2, "cp: cannot overwrite non-directory '%s' with directory '%s'\n", dst, src);
			return 1;
		}
		if (verbose && !exists)
			printf("'%s' -> '%s'\n", src, dst);
		return copy_dir(src, dst, &st, exists);
	}
	if (exists && S_ISDIR(dst_st.st_mode)) {
		dprintf(2, "cp: cannot overwrite directory '%s' with non-directory '%s'\n", dst, src);
		return 1;
	}
	if (exists && noclobber)
		return 0;
	if (exists && interactive && !confirm(dst))
		return 0;
	if (verbose)
		printf("'%s' -> '%s'\n", src, dst);
	if (S_ISLNK(st.st_mode)) {
		n = readlink(src, target, sizeof target - 1);
		if (n < 0)
			return fail("cannot read symbolic link", src);
		target[n] = 0;
		if (exists)
			unlink(dst);
		if (symlink(target, dst) < 0)
			return fail("cannot create symbolic link", dst);
		if (preserve)
			keep_attrs(-1, dst, &st);
		return 0;
	}
	if (!S_ISREG(st.st_mode) && recursive) {
		dprintf(2, "cp: cannot copy special file '%s'\n", src);
		return 1;
	}
	return copy_file(src, dst, &st, exists);
}

static const char *base(const char *path, char *buf, size_t size)
{
	size_t len = strlen(path);
	const char *b;
	while (len > 1 && path[len - 1] == '/')
		len--;
	for (b = path + len; b > path && b[-1] != '/'; b--)
		;
	snprintf(buf, size, "%.*s", (int)(len - (b - path)), b);
	return buf;
}

int main(int argc, char **argv)
{
	struct stat st;
	char path[4096], name[256];
	const char *dst;
	int c, i, ret = 0, n;
	argv[0] = "cp";
	while ((c = getopt(argc, argv, "aRrfinpPdvL")) != -1) {
		switch (c) {
		case 'a': recursive = preserve = nofollow = 1; break;
		case 'R': case 'r': recursive = 1; break;
		case 'f': force = 1; noclobber = 0; break;
		case 'i': interactive = 1; noclobber = 0; break;
		case 'n': noclobber = 1; interactive = 0; break;
		case 'p': preserve = 1; break;
		case 'P': case 'd': nofollow = 1; break;
		case 'L': nofollow = 0; break;
		case 'v': verbose = 1; break;
		default:
			dprintf(2, "Try 'cp --help' for more information.\n");
			return 1;
		}
	}
	if (nofollow < 0)
		nofollow = recursive;
	n = argc - optind;
	if (n < 1) {
		dprintf(2, "cp: missing file operand\nTry 'cp --help' for more information.\n");
		return 1;
	}
	if (n < 2) {
		dprintf(2, "cp: missing destination file operand after '%s'\nTry 'cp --help' for more information.\n", argv[optind]);
		return 1;
	}
	dst = argv[argc - 1];
	if (stat(dst, &st) < 0 || !S_ISDIR(st.st_mode)) {
		if (n > 2) {
			dprintf(2, "cp: target '%s': Not a directory\n", dst);
			return 1;
		}
		top_src = argv[optind];
		top_dst = dst;
		return copy(argv[optind], dst);
	}
	for (i = optind; i < argc - 1; i++) {
		base(argv[i], name, sizeof name);
		snprintf(path, sizeof path, "%s%s%s", dst, dst[strlen(dst) - 1] == '/' ? "" : "/", name);
		top_src = argv[i];
		top_dst = path;
		top_ino = 0;
		ret |= copy(argv[i], path);
	}
	return ret;
}
