#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int make(char *path, int parents)
{
	char *s;
	if (!*path) {
		errno = ENOENT;
		return -1;
	}
	if (parents) {
		for (s = path + 1; *s; s++) {
			if (*s != '/')
				continue;
			*s = 0;
			if (mkdir(path, 0755) < 0 && errno != EEXIST)
				return -1;
			*s = '/';
		}
	}
	if (mkdir(path, 0755) < 0 && !(parents && errno == EEXIST))
		return -1;
	return 0;
}

int main(int argc, char **argv)
{
	int i = 1, parents = 0, ret = 0;
	if (argc > 1 && !strcmp(argv[1], "-p")) {
		parents = 1;
		i++;
	}
	if (i == argc) {
		dprintf(2, "usage: mkdir [-p] DIR...\n");
		return 2;
	}
	for (; i < argc; i++) {
		if (make(argv[i], parents) < 0) {
			dprintf(2, "mkdir: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
		}
	}
	return ret;
}
