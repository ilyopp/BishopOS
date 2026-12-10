#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/reboot.h>

int main(void)
{
	sync();
	reboot(RB_AUTOBOOT);
	dprintf(2, "reboot: %s\n", strerror(errno));
	return 1;
}
