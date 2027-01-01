#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>

int main(int argc, char **argv)
{
	int i, ret = 0;
	if (argc < 2) {
		dprintf(2, "usage: umount DIR...\n");
		return 2;
	}
	for (i = 1; i < argc; i++) {
		if (umount(argv[i]) < 0) {
			dprintf(2, "umount: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
		}
	}
	return ret;
}
