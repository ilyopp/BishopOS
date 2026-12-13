#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

static const struct {
	char opt;
	const char *name;
} kinds[] = { { 'U', "user" }, { 'C', "cgroup" }, { 'i', "ipc" }, { 'u', "uts" }, { 'n', "net" }, { 'p', "pid" }, { 'T', "time" }, { 'm', "mnt" } };

int main(int argc, char **argv)
{
	long target = 0;
	int want[8] = { 0 }, i, k, any = 0, fds[8], st;
	char *sh[] = { getenv("SHELL") ? getenv("SHELL") : "/bin/sh", NULL };
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (!strcmp(a, "-t") || !strcmp(a, "--target")) {
			if (++i >= argc)
				goto usage;
			target = strtol(argv[i], NULL, 10);
			continue;
		}
		if (!strcmp(a, "--all")) {
			for (k = 0; k < 8; k++)
				want[k] = 2;
			continue;
		}
		for (a++; *a; a++) {
			if (*a == 't' && a[1]) {
				target = strtol(a + 1, NULL, 10);
				break;
			}
			if (*a == 'a') {
				for (k = 0; k < 8; k++)
					want[k] = 2;
				continue;
			}
			for (k = 0; k < 8 && kinds[k].opt != *a; k++)
				;
			if (k == 8)
				goto usage;
			want[k] = 1;
		}
	}
	if (target <= 0)
		goto usage;
	for (k = 0; k < 8; k++) {
		char path[64], self[64], a[64] = "", b[64] = "";
		fds[k] = -1;
		if (!want[k])
			continue;
		snprintf(path, sizeof path, "/proc/%ld/ns/%s", target, kinds[k].name);
		snprintf(self, sizeof self, "/proc/self/ns/%s", kinds[k].name);
		if (want[k] == 2 && (readlink(path, a, sizeof a - 1) < 0 || readlink(self, b, sizeof b - 1) < 0 || !strcmp(a, b)))
			continue;
		if ((fds[k] = open(path, O_RDONLY | O_CLOEXEC)) < 0) {
			fprintf(stderr, "nsenter: cannot open %s: %s\n", path, strerror(errno));
			return 1;
		}
		any = 1;
	}
	if (!any)
		goto usage;
	for (k = 0; k < 8; k++)
		if (fds[k] >= 0) {
			if (syscall(308, fds[k], 0) < 0) {
				fprintf(stderr, "nsenter: reassociate to namespace '%s' failed: %s\n", kinds[k].name, strerror(errno));
				return 1;
			}
			close(fds[k]);
		}
	if (want[5]) {
		pid_t pid = fork();
		if (pid < 0) {
			perror("nsenter: fork");
			return 1;
		}
		if (pid) {
			signal(SIGINT, SIG_IGN);
			while (waitpid(pid, &st, 0) < 0)
				if (errno != EINTR)
					return 1;
			return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
		}
	}
	if (i < argc)
		execvp(argv[i], argv + i);
	else
		execvp(sh[0], sh);
	fprintf(stderr, "nsenter: %s: %s\n", i < argc ? argv[i] : sh[0], strerror(errno));
	return errno == ENOENT ? 127 : 126;
usage:
	fprintf(stderr, "usage: nsenter -t PID [-a] [-m] [-u] [-i] [-n] [-p] [-U] [-C] [-T] [COMMAND [ARG]...]\n");
	return 1;
}
