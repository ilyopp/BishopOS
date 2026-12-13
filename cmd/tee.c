#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int put(int fd, const char *b, ssize_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, b, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		b += w;
		n -= w;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int fds[256], n = 0, i, c, flags = O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, status = 0;
	char buf[65536];
	ssize_t r;
	while ((c = getopt(argc, argv, "ai")) != -1) {
		if (c == 'a')
			flags = (flags & ~O_TRUNC) | O_APPEND;
		else if (c == 'i')
			signal(SIGINT, SIG_IGN);
		else {
			fprintf(stderr, "usage: tee [-a] [-i] [FILE...]\n");
			return 2;
		}
	}
	fds[n++] = 1;
	for (i = optind; i < argc && n < 256; i++) {
		int fd = open(argv[i], flags, 0666);
		if (fd < 0) {
			fprintf(stderr, "tee: %s: %s\n", argv[i], strerror(errno));
			status = 1;
		} else
			fds[n++] = fd;
	}
	while ((r = read(0, buf, sizeof buf)) != 0) {
		if (r < 0) {
			if (errno == EINTR)
				continue;
			perror("tee");
			return 1;
		}
		for (i = 0; i < n; i++)
			if (fds[i] >= 0 && put(fds[i], buf, r) < 0) {
				fprintf(stderr, "tee: %s\n", i ? argv[optind + i - 1] : "standard output");
				fds[i] = -1;
				status = 1;
			}
	}
	for (i = 1; i < n; i++)
		if (fds[i] >= 0 && close(fds[i]) < 0)
			status = 1;
	return status;
}
