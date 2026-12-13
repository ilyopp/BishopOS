#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
	const char *spec = NULL;
	char *end;
	long long size, mult = 1;
	int c, nocreate = 0, status = 0;
	char op = 0;
	while ((c = getopt(argc, argv, "s:c")) != -1)
		switch (c) {
		case 's': spec = optarg; break;
		case 'c': nocreate = 1; break;
		default: goto usage;
		}
	if (!spec || optind == argc)
		goto usage;
	if (strchr("+-<>/%", *spec))
		op = *spec++;
	size = strtoll(spec, &end, 10);
	if (end == spec || size < 0)
		goto usage;
	switch (*end) {
	case 'K': mult = 1024LL; break;
	case 'M': mult = 1024LL << 10; break;
	case 'G': mult = 1024LL << 20; break;
	case 'T': mult = 1024LL << 30; break;
	case 0: break;
	default: goto usage;
	}
	if (*end && (end[1] && strcmp(end + 1, "iB") && strcmp(end + 1, "B")))
		goto usage;
	size *= mult;
	for (; optind < argc; optind++) {
		struct stat st;
		long long cur, want;
		int fd = open(argv[optind], O_WRONLY | O_CLOEXEC | (nocreate ? 0 : O_CREAT), 0666);
		if (fd < 0) {
			if (!(nocreate && errno == ENOENT)) {
				fprintf(stderr, "truncate: %s: %s\n", argv[optind], strerror(errno));
				status = 1;
			}
			continue;
		}
		cur = fstat(fd, &st) == 0 ? st.st_size : 0;
		want = op == '+' ? cur + size : op == '-' ? cur - size : op == '<' ? (cur < size ? cur : size) :
		       op == '>' ? (cur > size ? cur : size) : op == '/' ? (size ? cur / size * size : cur) :
		       op == '%' ? (size ? (cur + size - 1) / size * size : cur) : size;
		if (want < 0)
			want = 0;
		if (ftruncate(fd, want) < 0) {
			fprintf(stderr, "truncate: %s: %s\n", argv[optind], strerror(errno));
			status = 1;
		}
		close(fd);
	}
	return status;
usage:
	fprintf(stderr, "usage: truncate [-c] -s [+-<>/%%]SIZE[K|M|G|T] FILE...\n");
	return 2;
}
