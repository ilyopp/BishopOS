#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: nohup COMMAND [ARG...]\n");
		return 125;
	}
	signal(SIGHUP, SIG_IGN);
	if (isatty(1)) {
		int fd = open("nohup.out", O_WRONLY | O_CREAT | O_APPEND, 0600);
		if (fd < 0) {
			char path[4096];
			const char *home = getenv("HOME");
			snprintf(path, sizeof path, "%s/nohup.out", home ? home : "");
			fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
		}
		if (fd < 0) {
			perror("nohup: nohup.out");
			return 125;
		}
		fprintf(stderr, "nohup: ignoring input and appending output to 'nohup.out'\n");
		dup2(fd, 1);
		close(fd);
	}
	if (isatty(2))
		dup2(1, 2);
	if (isatty(0)) {
		int fd = open("/dev/null", O_RDONLY);
		if (fd >= 0) {
			dup2(fd, 0);
			close(fd);
		}
	}
	execvp(argv[1], argv + 1);
	fprintf(stderr, "nohup: %s: %s\n", argv[1], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
