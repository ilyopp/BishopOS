#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define CDROMEJECT     0x5309
#define CDROMCLOSETRAY 0x5319
#define CDROM_LOCKDOOR 0x5329

int main(int argc, char **argv)
{
	const char *dev = NULL;
	int i, close_tray = 0, fd;
	for (i = 1; i < argc; i++)
		if (!strcmp(argv[i], "-t") || !strcmp(argv[i], "--trayclose"))
			close_tray = 1;
		else if (argv[i][0] == '-') {
			fprintf(stderr, "usage: eject [-t] [DEVICE]\n");
			return 1;
		} else
			dev = argv[i];
	if (!dev)
		dev = access("/dev/cdrom", F_OK) == 0 ? "/dev/cdrom" : "/dev/sr0";
	if ((fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0) {
		fprintf(stderr, "eject: %s: %s\n", dev, strerror(errno));
		return 1;
	}
	if (!close_tray)
		ioctl(fd, CDROM_LOCKDOOR, 0);
	if (ioctl(fd, close_tray ? CDROMCLOSETRAY : CDROMEJECT, 0) < 0) {
		fprintf(stderr, "eject: %s: unable to %s: %s\n", dev, close_tray ? "close tray" : "eject", strerror(errno));
		close(fd);
		return 1;
	}
	close(fd);
	return 0;
}
