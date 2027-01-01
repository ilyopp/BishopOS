#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/wait.h>

int main(int argc, char **argv)
{
	struct timespec a, b;
	struct rusage ru;
	int i = 1, st, portable = 0;
	pid_t pid;
	if (i < argc && !strcmp(argv[i], "-p")) {
		portable = 1;
		i++;
	}
	if (i < argc && !strcmp(argv[i], "--"))
		i++;
	if (i >= argc) {
		fprintf(stderr, "usage: time [-p] COMMAND [ARG]...\n");
		return 2;
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	if ((pid = fork()) < 0) {
		perror("time: fork");
		return 125;
	}
	if (!pid) {
		execvp(argv[i], argv + i);
		fprintf(stderr, "time: %s: %s\n", argv[i], strerror(errno));
		_exit(errno == ENOENT ? 127 : 126);
	}
	signal(SIGINT, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);
	while (wait4(pid, &st, 0, &ru) < 0)
		if (errno != EINTR) {
			perror("time: wait");
			return 125;
		}
	clock_gettime(CLOCK_MONOTONIC, &b);
	{
		double real = (double)(b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
		double user = (double)ru.ru_utime.tv_sec + ru.ru_utime.tv_usec / 1e6;
		double sys = (double)ru.ru_stime.tv_sec + ru.ru_stime.tv_usec / 1e6;
		if (portable)
			fprintf(stderr, "real %.2f\nuser %.2f\nsys %.2f\n", real, user, sys);
		else
			fprintf(stderr, "real\t%dm%.3fs\nuser\t%dm%.3fs\nsys\t%dm%.3fs\n", (int)(real / 60), real - 60 * (int)(real / 60),
				(int)(user / 60), user - 60 * (int)(user / 60), (int)(sys / 60), sys - 60 * (int)(sys / 60));
	}
	if (WIFSIGNALED(st)) {
		fprintf(stderr, "time: command terminated by signal %d\n", WTERMSIG(st));
		return 128 + WTERMSIG(st);
	}
	return WEXITSTATUS(st);
}
