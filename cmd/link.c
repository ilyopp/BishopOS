#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int un = !strcmp(me, "unlink");
	if (argc != (un ? 2 : 3)) {
		fprintf(stderr, un ? "usage: unlink FILE\n" : "usage: link FILE NEWNAME\n");
		return 1;
	}
	if ((un ? unlink(argv[1]) : link(argv[1], argv[2])) < 0) {
		fprintf(stderr, "%s: %s: %s\n", me, argv[un ? 1 : 2], strerror(errno));
		return 1;
	}
	return 0;
}
