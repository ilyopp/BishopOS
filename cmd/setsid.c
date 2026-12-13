#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

int main(int argc, char **argv)
{
	int i = 1, wait_child = 0, st;
	pid_t pid;
	if (i < argc && (!strcmp(argv[i], "-w") || !strcmp(argv[i], "--wait"))) {
		wait_child = 1;
		i++;
	}
	if (i >= argc) {
		fprintf(stderr, "usage: setsid [-w] COMMAND [ARG...]\n");
		return 1;
	}
	if (getpgrp() == getpid()) {
		if ((pid = fork()) < 0) {
			perror("setsid: fork");
			return 1;
		}
		if (pid) {
			if (!wait_child)
				return 0;
			while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
				;
			return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
		}
	}
	if (setsid() < 0) {
		perror("setsid");
		return 1;
	}
	execvp(argv[i], argv + i);
	fprintf(stderr, "setsid: %s: %s\n", argv[i], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
