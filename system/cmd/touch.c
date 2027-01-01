#include <ctype.h>
#include <date.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int stamp(const char *s, time_t *t)
{
	char text[32];
	size_t n = strspn(s, "0123456789");
	time_t now = time(NULL);
	int year = localtime(&now)->tm_year + 1900;
	const char *sec = "00";
	if (s[n] == '.') {
		sec = s + n + 1;
		if (strlen(sec) != 2 || !isdigit((unsigned char)sec[0]) || !isdigit((unsigned char)sec[1]))
			return -1;
	} else if (s[n]) {
		return -1;
	}
	if (n == 12) {
		year = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + s[3] - '0';
		s += 4;
	} else if (n == 10) {
		year = (s[0] - '0') * 10 + s[1] - '0';
		year += year < 69 ? 2000 : 1900;
		s += 2;
	} else if (n != 8) {
		return -1;
	}
	snprintf(text, sizeof text, "%04d-%.2s-%.2s %.2s:%.2s:%s", year, s, s + 2, s + 4, s + 6, sec);
	return date_parse(text, t);
}

int main(int argc, char **argv)
{
	struct timespec ts[2];
	struct stat ref;
	const char *refname = NULL, *when = NULL;
	time_t t = 0;
	int c, i, fd, ret = 0, nocreate = 0, nofollow = 0, which = 0;
	argv[0] = "touch";
	while ((c = getopt(argc, argv, "acd:mhr:t:")) != -1) {
		switch (c) {
		case 'a': which |= 1; break;
		case 'm': which |= 2; break;
		case 'c': nocreate = 1; break;
		case 'h': nofollow = 1; break;
		case 'r': refname = optarg; break;
		case 'd':
		case 't':
			when = optarg;
			t = time(NULL);
			if ((c == 'd' ? date_parse(when, &t) : stamp(when, &t)) < 0) {
				dprintf(2, "touch: invalid date '%s'\n", when);
				return 1;
			}
			break;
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
	if (refname && when) {
		dprintf(2, "touch: cannot specify times from more than one source\n");
		return 1;
	}
	if (when) {
		ts[0].tv_sec = ts[1].tv_sec = t;
		ts[0].tv_nsec = ts[1].tv_nsec = 0;
	}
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
