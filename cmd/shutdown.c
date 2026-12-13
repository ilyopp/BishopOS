#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/reboot.h>

static int act(int sig, unsigned cmd, int force, const char *name)
{
	if (!force && kill(1, sig) == 0)
		return 0;
	if (!force && errno == EPERM) {
		fprintf(stderr, "%s: must be root\n", name);
		return 1;
	}
	sync();
	reboot(cmd);
	fprintf(stderr, "%s: %s\n", name, strerror(errno));
	return 1;
}

int main(int argc, char **argv)
{
	const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int sig = SIGUSR2, force = 0, i;
	unsigned cmd = RB_POWER_OFF;
	long delay = 0;
	if (!strcmp(name, "halt")) {
		sig = SIGUSR1;
		cmd = RB_HALT_SYSTEM;
		for (i = 1; i < argc; i++)
			if (!strcmp(argv[i], "-f"))
				force = 1;
			else if (!strcmp(argv[i], "-p")) {
				sig = SIGUSR2;
				cmd = RB_POWER_OFF;
			} else {
				fprintf(stderr, "usage: halt [-f] [-p]\n");
				return 2;
			}
		return act(sig, cmd, force, name);
	}
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		const char *o;
		for (o = argv[i] + 1; *o; o++)
			switch (*o) {
			case 'r':
				sig = SIGTERM;
				cmd = RB_AUTOBOOT;
				break;
			case 'h':
			case 'P':
				sig = SIGUSR2;
				cmd = RB_POWER_OFF;
				break;
			case 'H':
				sig = SIGUSR1;
				cmd = RB_HALT_SYSTEM;
				break;
			case 'f':
				force = 1;
				break;
			default:
				fprintf(stderr, "usage: shutdown [-r|-h|-P|-H] [-f] [now|+MIN|HH:MM] [MESSAGE]\n");
				return 2;
			}
	}
	if (i < argc) {
		const char *t = argv[i++];
		if (!strcmp(t, "now"))
			delay = 0;
		else if (*t == '+')
			delay = atol(t + 1) * 60;
		else if (strchr(t, ':')) {
			time_t now = time(NULL);
			struct tm tm;
			localtime_r(&now, &tm);
			tm.tm_hour = atoi(t);
			tm.tm_min = atoi(strchr(t, ':') + 1);
			tm.tm_sec = 0;
			delay = (long)(mktime(&tm) - now);
			if (delay < 0)
				delay += 86400;
		} else {
			fprintf(stderr, "shutdown: invalid time '%s'\n", t);
			return 2;
		}
	}
	if (delay > 0) {
		printf("%s in %ld minute%s%s%s\n", cmd == RB_AUTOBOOT ? "Reboot" : cmd == RB_HALT_SYSTEM ? "Halt" : "Power-off",
		       (delay + 59) / 60, (delay + 59) / 60 == 1 ? "" : "s", i < argc ? ": " : "", i < argc ? argv[i] : "");
		fflush(stdout);
		sleep((unsigned)delay);
	}
	return act(sig, cmd, force, name);
}
