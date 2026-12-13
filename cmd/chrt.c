#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *policies[] = { "SCHED_OTHER", "SCHED_FIFO", "SCHED_RR", "SCHED_BATCH", "SCHED_ISO", "SCHED_IDLE", "SCHED_DEADLINE" };

static int usage(void)
{
	fprintf(stderr, "usage: chrt [-f|-r|-o|-b|-i] [-R] PRIO COMMAND [ARG]...\n"
			"       chrt [-f|-r|-o|-b|-i] -p [PRIO] PID\n"
			"       chrt -m\n");
	return 1;
}

static int show(long pid)
{
	int policy = (int)syscall(145, pid), prio;
	if (policy < 0 || syscall(143, pid, &prio) < 0) {
		fprintf(stderr, "chrt: pid %ld: %s\n", pid, strerror(errno));
		return 1;
	}
	printf("pid %ld's current scheduling policy: %s%s\n", pid, policies[(policy & 0xff) < 7 ? policy & 0xff : 0],
	       policy & 0x40000000 ? "|SCHED_RESET_ON_FORK" : "");
	printf("pid %ld's current scheduling priority: %d\n", pid, prio);
	return 0;
}

int main(int argc, char **argv)
{
	int policy = -1, i, by_pid = 0, reset = 0, prio;
	char *end;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *o;
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (o = argv[i] + 1; *o; o++)
			switch (*o) {
			case 'o': policy = 0; break;
			case 'f': policy = 1; break;
			case 'r': policy = 2; break;
			case 'b': policy = 3; break;
			case 'i': policy = 5; break;
			case 'p': by_pid = 1; break;
			case 'R': reset = 1; break;
			case 'm': {
				int p;
				for (p = 0; p < 6; p++)
					if (p != 4)
						printf("%s min/max priority\t: %ld/%ld\n", policies[p], syscall(147, p), syscall(146, p));
				return 0;
			}
			default:
				return usage();
			}
	}
	if (by_pid && argc - i == 1)
		return show(strtol(argv[i], NULL, 10));
	if (argc - i < (by_pid ? 2 : 2))
		return usage();
	prio = (int)strtol(argv[i], &end, 10);
	if (*end)
		return usage();
	if (policy < 0)
		policy = 2;
	if (by_pid) {
		long pid = strtol(argv[i + 1], NULL, 10);
		if (syscall(144, pid, policy | (reset ? 0x40000000 : 0), &prio) < 0) {
			fprintf(stderr, "chrt: failed to set pid %ld's policy: %s\n", pid, strerror(errno));
			return 1;
		}
		return 0;
	}
	if (syscall(144, 0, policy | (reset ? 0x40000000 : 0), &prio) < 0) {
		fprintf(stderr, "chrt: failed to set policy: %s\n", strerror(errno));
		return 1;
	}
	execvp(argv[i + 1], argv + i + 1);
	fprintf(stderr, "chrt: %s: %s\n", argv[i + 1], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
