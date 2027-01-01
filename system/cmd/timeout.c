#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

static pid_t child;

static double duration(const char *s)
{
	char *end;
	double v = strtod(s, &end);
	if (end == s || v < 0)
		return -1;
	if (*end == 'm')
		v *= 60;
	else if (*end == 'h')
		v *= 3600;
	else if (*end == 'd')
		v *= 86400;
	else if (*end && *end != 's')
		return -1;
	return v;
}

static int signum(const char *s)
{
	static const struct {
		const char *name;
		int num;
	} names[] = { { "HUP", 1 }, { "INT", 2 }, { "QUIT", 3 }, { "KILL", 9 }, { "USR1", 10 }, { "USR2", 12 }, { "TERM", 15 } };
	size_t i;
	if (!strncmp(s, "SIG", 3))
		s += 3;
	if (*s >= '0' && *s <= '9')
		return atoi(s);
	for (i = 0; i < sizeof names / sizeof *names; i++)
		if (!strcmp(s, names[i].name))
			return names[i].num;
	return -1;
}

int main(int argc, char **argv)
{
	int c, sig = SIGTERM, st, preserve = 0, fired = 0;
	double secs, kill_after = 0;
	struct timespec ts;
	while ((c = getopt(argc, argv, "+s:k:p")) != -1)
		switch (c) {
		case 's':
			if ((sig = signum(optarg)) <= 0)
				goto usage;
			break;
		case 'k':
			if ((kill_after = duration(optarg)) < 0)
				goto usage;
			break;
		case 'p': preserve = 1; break;
		default: goto usage;
		}
	if (optind + 2 > argc || (secs = duration(argv[optind])) < 0)
		goto usage;
	if ((child = fork()) < 0) {
		perror("timeout: fork");
		return 125;
	}
	if (!child) {
		execvp(argv[optind + 1], argv + optind + 1);
		fprintf(stderr, "timeout: %s: %s\n", argv[optind + 1], strerror(errno));
		_exit(errno == ENOENT ? 127 : 126);
	}
	if (secs > 0) {
		ts.tv_sec = (time_t)secs;
		ts.tv_nsec = (long)((secs - ts.tv_sec) * 1e9);
		for (;;) {
			pid_t r = waitpid(child, &st, WNOHANG);
			struct timespec step = { 0, 20000000 };
			if (r == child)
				goto done;
			if (ts.tv_sec < 0 || (ts.tv_sec == 0 && ts.tv_nsec <= 0))
				break;
			nanosleep(&step, NULL);
			ts.tv_nsec -= step.tv_nsec;
			if (ts.tv_nsec < 0) {
				ts.tv_nsec += 1000000000L;
				ts.tv_sec--;
			}
		}
		kill(child, sig);
		if (kill_after > 0) {
			double left = kill_after;
			while (left > 0 && waitpid(child, &st, WNOHANG) == 0) {
				struct timespec step = { 0, 20000000 };
				nanosleep(&step, NULL);
				left -= 0.02;
			}
			if (left <= 0)
				kill(child, SIGKILL);
		}
		fired = 1;
	}
	while (waitpid(child, &st, 0) < 0 && errno == EINTR)
		;
done:
	if (fired && !preserve)
		return WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL ? 137 : 124;
	if (WIFSIGNALED(st))
		return 128 + WTERMSIG(st);
	return WEXITSTATUS(st);
usage:
	fprintf(stderr, "usage: timeout [-s SIGNAL] [-k DURATION] [-p] DURATION COMMAND [ARG...]\n");
	return 125;
}
