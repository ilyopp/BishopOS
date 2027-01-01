#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/reboot.h>

int main(int argc, char **argv)
{
	int force = 0, i;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-f")) {
			force = 1;
		} else {
			dprintf(2, "poweroff: invalid option '%s'\nusage: poweroff [-f]\n", argv[i]);
			return 2;
		}
	}
	if (!force && kill(1, SIGUSR2) == 0)
		return 0;
	if (!force && errno == EPERM) {
		dprintf(2, "poweroff: must be root\n");
		return 1;
	}
	sync();
	reboot(RB_POWER_OFF);
	dprintf(2, "poweroff: %s\n", strerror(errno));
	return 1;
}
