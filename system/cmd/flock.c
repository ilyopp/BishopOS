#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/wait.h>

int main(int argc, char **argv)
{
	int i = 1, op = LOCK_EX, nb = 0, fd, st, code = 1;
	char *end;
	pid_t pid;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		if (!strcmp(argv[i], "-s"))
			op = LOCK_SH;
		else if (!strcmp(argv[i], "-x"))
			op = LOCK_EX;
		else if (!strcmp(argv[i], "-u"))
			op = LOCK_UN;
		else if (!strcmp(argv[i], "-n"))
			nb = LOCK_NB;
		else if (!strcmp(argv[i], "-E") && i + 1 < argc)
			code = atoi(argv[++i]);
		else
			goto usage;
	if (i >= argc)
		goto usage;
	fd = (int)strtol(argv[i], &end, 10);
	if (*end || end == argv[i]) {
		if ((fd = open(argv[i], O_RDONLY | O_CREAT | O_NOCTTY | O_CLOEXEC, 0666)) < 0 &&
		    (fd = open(argv[i], O_RDONLY | O_CLOEXEC)) < 0) {
			fprintf(stderr, "flock: %s: %s\n", argv[i], strerror(errno));
			return 1;
		}
		if (i + 1 >= argc)
			goto usage;
	} else if (i + 1 < argc)
		goto usage;
	while (flock(fd, op | nb) < 0) {
		if (errno == EINTR)
			continue;
		if (errno == EWOULDBLOCK)
			return code;
		perror("flock");
		return 1;
	}
	if (i + 1 >= argc)
		return 0;
	i++;
	if (!strcmp(argv[i], "-c") && i + 1 < argc) {
		argv[i - 1] = "sh";
		argv[i] = "-c";
		i--;
	}
	if ((pid = fork()) < 0) {
		perror("flock: fork");
		return 1;
	}
	if (!pid) {
		execvp(argv[i], argv + i);
		fprintf(stderr, "flock: %s: %s\n", argv[i], strerror(errno));
		_exit(errno == ENOENT ? 127 : 126);
	}
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
usage:
	fprintf(stderr, "usage: flock [-s|-x|-u] [-n] [-E CODE] FILE COMMAND [ARG...] | FILE -c CMD | FD\n");
	return 1;
}
