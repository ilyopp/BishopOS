#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static long long size(const char *s)
{
	char *end;
	long long v = strtoll(s, &end, 0);
	switch (*end) {
	case 'K': case 'k': v <<= 10; break;
	case 'M': case 'm': v <<= 20; break;
	case 'G': case 'g': v <<= 30; break;
	case 'T': case 't': v <<= 40; break;
	case 0: break;
	default: return -1;
	}
	return end == s ? -1 : v;
}

int main(int argc, char **argv)
{
	long long len = -1, off = 0;
	int c, mode = 0, fd;
	while ((c = getopt(argc, argv, "l:o:npd")) != -1)
		switch (c) {
		case 'l': len = size(optarg); break;
		case 'o': off = size(optarg); break;
		case 'n': mode |= 1; break;
		case 'p': mode |= 2 | 1; break;
		case 'd': break;
		default: goto usage;
		}
	if (len <= 0 || off < 0 || optind + 1 != argc)
		goto usage;
	if ((fd = open(argv[optind], O_WRONLY | O_CREAT | O_CLOEXEC, 0666)) < 0) {
		fprintf(stderr, "fallocate: %s: %s\n", argv[optind], strerror(errno));
		return 1;
	}
	if (fallocate(fd, mode, off, len) < 0) {
		fprintf(stderr, "fallocate: %s: %s\n", argv[optind], strerror(errno));
		return 1;
	}
	return close(fd) < 0;
usage:
	fprintf(stderr, "usage: fallocate -l LENGTH [-o OFFSET] [-n] [-p] FILE\n");
	return 1;
}
