#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

int main(int argc, char **argv)
{
	int i = 1, quiet = 0, devno = 0;
	struct stat st, up;
	char parent[4096];
	for (; i < argc && argv[i][0] == '-'; i++)
		if (!strcmp(argv[i], "-q"))
			quiet = 1;
		else if (!strcmp(argv[i], "-d"))
			devno = 1;
		else
			break;
	if (i + 1 != argc) {
		fprintf(stderr, "usage: mountpoint [-q] [-d] DIR\n");
		return 1;
	}
	if (stat(argv[i], &st) < 0) {
		if (!quiet)
			perror(argv[i]);
		return 1;
	}
	snprintf(parent, sizeof parent, "%s/..", argv[i]);
	if (!S_ISDIR(st.st_mode) || stat(parent, &up) < 0 || (st.st_dev == up.st_dev && st.st_ino != up.st_ino)) {
		if (!quiet)
			printf("%s is not a mountpoint\n", argv[i]);
		return 32;
	}
	if (devno)
		printf("%u:%u\n", major(st.st_dev), minor(st.st_dev));
	else if (!quiet)
		printf("%s is a mountpoint\n", argv[i]);
	return 0;
}
