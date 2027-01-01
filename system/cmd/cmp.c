#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int quiet;

static int open_in(const char *name)
{
	int fd = strcmp(name, "-") ? open(name, O_RDONLY | O_CLOEXEC) : 0;
	if (fd < 0 && !quiet)
		dprintf(2, "cmp: %s: %s\n", name, strerror(errno));
	return fd;
}

static ssize_t fill(int fd, char *buf, size_t cap)
{
	size_t got = 0;
	while (got < cap) {
		ssize_t n = read(fd, buf + got, cap - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (!n)
			break;
		got += n;
	}
	return got;
}

int main(int argc, char **argv)
{
	static char ba[65536], bb[65536];
	int i, verbose = 0, fa, fb, ret = 0;
	unsigned long long byte = 1, line = 1;
	int last_nl = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "--silent") || !strcmp(argv[i], "--quiet"))
			quiet = 1;
		else if (!strcmp(argv[i], "-l") || !strcmp(argv[i], "--verbose"))
			verbose = 1;
		else if (!strcmp(argv[i], "--")) {
			i++;
			break;
		} else {
			dprintf(2, "cmp: invalid option -- '%s'\n", argv[i] + 1);
			return 2;
		}
	}
	if (argc - i < 1 || argc - i > 2) {
		dprintf(2, argc - i < 1 ? "cmp: missing operand after 'cmp'\n" : "cmp: extra operand '%s'\n", argv[argc - 1]);
		return 2;
	}
	{
		const char *na = argv[i], *nb = argc - i == 2 ? argv[i + 1] : "-";
		if ((fa = open_in(na)) < 0 || (fb = open_in(nb)) < 0)
			return 2;
		for (;;) {
			ssize_t la = fill(fa, ba, sizeof ba), lb = fill(fb, bb, sizeof bb), k, m;
			if (la < 0 || lb < 0) {
				dprintf(2, "cmp: %s: %s\n", la < 0 ? na : nb, strerror(errno));
				return 2;
			}
			m = la < lb ? la : lb;
			for (k = 0; k < m; k++, byte++) {
				if (ba[k] != bb[k]) {
					if (quiet)
						return 1;
					if (!verbose) {
						printf("%s %s differ: char %llu, line %llu\n", na, nb, byte, line);
						return 1;
					}
					printf("%llu %3o %3o\n", byte, (unsigned char)ba[k], (unsigned char)bb[k]);
					ret = 1;
				}
				last_nl = ba[k] == '\n';
				line += last_nl;
			}
			if (la != lb) {
				if (!quiet) {
					fflush(stdout);
					if (byte == 1)
						dprintf(2, "cmp: EOF on '%s' which is empty\n", la < lb ? na : nb);
					else
						dprintf(2, "cmp: EOF on '%s' after byte %llu, %sline %llu\n", la < lb ? na : nb, byte - 1,
							last_nl ? "" : "in ", line - last_nl);
				}
				return 1;
			}
			if (!la)
				return ret;
		}
	}
}
