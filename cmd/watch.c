#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

int main(int argc, char **argv)
{
	double every = 2;
	int c, title = 1, i, beep_err = 0, exit_err = 0;
	char cmd[8192] = "", host[256] = "";
	while ((c = getopt(argc, argv, "+n:tbe")) != -1)
		switch (c) {
		case 'n':
			every = strtod(optarg, NULL);
			if (every < 0.1)
				every = 0.1;
			break;
		case 't': title = 0; break;
		case 'b': beep_err = 1; break;
		case 'e': exit_err = 1; break;
		default: goto usage;
		}
	if (optind >= argc)
		goto usage;
	for (i = optind; i < argc; i++) {
		strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 2);
		if (i + 1 < argc)
			strcat(cmd, " ");
	}
	gethostname(host, sizeof host - 1);
	for (;;) {
		pid_t pid;
		int st;
		time_t now = time(NULL);
		struct tm tm;
		char when[64];
		struct timespec ts = { (time_t)every, (long)((every - (time_t)every) * 1e9) };
		printf("\033[H\033[2J");
		if (title) {
			localtime_r(&now, &tm);
			strftime(when, sizeof when, "%a %b %e %H:%M:%S %Y", &tm);
			printf("Every %.1fs: %s\t%s: %s\n\n", every, cmd, host, when);
		}
		fflush(stdout);
		if ((pid = fork()) < 0) {
			perror("watch: fork");
			return 1;
		}
		if (!pid) {
			char *args[] = { "sh", "-c", cmd, NULL };
			execvp("sh", args);
			_exit(127);
		}
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		if (!WIFEXITED(st) || WEXITSTATUS(st)) {
			if (beep_err)
				putchar('\a');
			if (exit_err) {
				fflush(stdout);
				return 1;
			}
		}
		fflush(stdout);
		nanosleep(&ts, NULL);
	}
usage:
	fprintf(stderr, "usage: watch [-n SECONDS] [-t] [-b] [-e] COMMAND\n");
	return 1;
}
