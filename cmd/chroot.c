#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char *sh[] = { "/bin/sh", NULL };
	if (argc < 2) {
		fprintf(stderr, "usage: chroot DIR [command [args]]\n");
		return 2;
	}
	if (chroot(argv[1]) < 0 || chdir("/") < 0) {
		fprintf(stderr, "chroot: %s: %s\n", argv[1], strerror(errno));
		return 1;
	}
	execvp(argc > 2 ? argv[2] : sh[0], argc > 2 ? argv + 2 : sh);
	fprintf(stderr, "chroot: %s: %s\n", argc > 2 ? argv[2] : sh[0], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
