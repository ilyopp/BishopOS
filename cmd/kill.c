#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = {
	NULL, "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1", "SEGV",
	"USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP", "TTIN", "TTOU",
	"URG", "XCPU", "XFSZ", "VTALRM", "PROF", "WINCH", "POLL", "PWR", "SYS",
};
#define NSIG_NAMES ((int)(sizeof names / sizeof *names))

static int lookup(const char *s)
{
	char *end;
	int i;
	if (*s >= '0' && *s <= '9') {
		i = strtol(s, &end, 10);
		return *end || i > 64 ? -1 : i;
	}
	if (!strncmp(s, "SIG", 3))
		s += 3;
	for (i = 1; i < NSIG_NAMES; i++)
		if (!strcmp(s, names[i]))
			return i;
	if (!strcmp(s, "IO"))
		return 29;
	if (!strcmp(s, "IOT"))
		return 6;
	return -1;
}

int main(int argc, char **argv)
{
	int sig = SIGTERM, i = 1, ret = 0, n;
	char *end;
	long pid;
	if (argc > 1 && (!strcmp(argv[1], "-l") || !strcmp(argv[1], "-L"))) {
		if (argc > 2) {
			for (i = 2; i < argc; i++) {
				n = strtol(argv[i], &end, 10);
				if (*end || n < 1 || n >= NSIG_NAMES) {
					n = lookup(argv[i]);
					if (n < 1) {
						dprintf(2, "kill: unknown signal: %s\n", argv[i]);
						return 1;
					}
					printf("%d\n", n);
				} else {
					printf("%s\n", names[n > 128 ? n - 128 : n]);
				}
			}
			return 0;
		}
		for (i = 1; i < NSIG_NAMES; i++) {
			if (argv[1][1] == 'L')
				printf("%2d %-8s%s", i, names[i], i % 7 == 0 || i == NSIG_NAMES - 1 ? "\n" : "");
			else
				printf("%s%s", names[i], i == NSIG_NAMES - 1 ? "\n" : " ");
		}
		return 0;
	}
	if (i < argc && (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-n"))) {
		if (i + 1 >= argc || (sig = lookup(argv[i + 1])) < 0) {
			dprintf(2, "kill: unknown signal: %s\n", i + 1 < argc ? argv[i + 1] : "");
			return 1;
		}
		i += 2;
	} else if (i < argc && argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "--")) {
		if ((sig = lookup(argv[i] + 1)) < 0) {
			dprintf(2, "kill: unknown signal: %s\n", argv[i] + 1);
			return 1;
		}
		i++;
	}
	if (i < argc && !strcmp(argv[i], "--"))
		i++;
	if (i >= argc) {
		dprintf(2, "kill: not enough arguments\n");
		return 1;
	}
	for (; i < argc; i++) {
		pid = strtol(argv[i], &end, 10);
		if (!*argv[i] || *end || pid > 2147483647L || pid < -2147483647L - 1) {
			dprintf(2, "kill: cannot find process \"%s\"\n", argv[i]);
			ret = 1;
			continue;
		}
		if (kill(pid, sig) < 0) {
			dprintf(2, "kill: (%ld): %s\n", pid, strerror(errno));
			ret = 1;
		}
	}
	return ret;
}
