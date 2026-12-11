#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
	struct timespec ts[2];
	struct stat ref;
	const char *refname = NULL;
	int c, i, fd, ret = 0, nocreate = 0, nofollow = 0, which = 0;
	argv[0] = "touch";
	while ((c = getopt(argc, argv, "acmhr:")) != -1) {
		switch (c) {
		case 'a': which |= 1; break;
		case 'm': which |= 2; break;
		case 'c': nocreate = 1; break;
		case 'h': nofollow = 1; break;
		case 'r': refname = optarg; break;
		default:
			dprintf(2, "Try 'touch --help' for more information.\n");
			return 1;
		}
	}
	if (optind >= argc) {
		dprintf(2, "touch: missing file operand\nTry 'touch --help' for more information.\n");
		return 1;
	}
	if (!which)
		which = 3;
	ts[0].tv_sec = ts[1].tv_sec = 0;
	ts[0].tv_nsec = ts[1].tv_nsec = UTIME_NOW;
	if (refname) {
		if (stat(refname, &ref) < 0) {
			dprintf(2, "touch: failed to get attributes of '%s': %s\n", refname, strerror(errno));
			return 1;
		}
		ts[0].tv_sec = ref.st_atime;
		ts[0].tv_nsec = ref.st_atime_nsec;
		ts[1].tv_sec = ref.st_mtime;
		ts[1].tv_nsec = ref.st_mtime_nsec;
	}
	if (!(which & 1))
		ts[0].tv_nsec = UTIME_OMIT;
	if (!(which & 2))
		ts[1].tv_nsec = UTIME_OMIT;
	for (i = optind; i < argc; i++) {
		if (utimensat(AT_FDCWD, argv[i], ts, nofollow ? AT_SYMLINK_NOFOLLOW : 0) == 0)
			continue;
		if (errno == ENOENT && nocreate)
			continue;
		if (errno == ENOENT) {
			fd = open(argv[i], O_WRONLY | O_CREAT | O_NOCTTY, 0666);
			if (fd >= 0) {
				close(fd);
				if (utimensat(AT_FDCWD, argv[i], ts, 0) == 0)
					continue;
			}
		}
		dprintf(2, "touch: cannot touch '%s': %s\n", argv[i], strerror(errno));
		ret = 1;
	}
	return ret;
}
