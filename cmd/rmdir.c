#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int i = 1, parents = 0, quiet = 0, status = 0;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "--ignore-fail-on-non-empty")) {
			quiet = 1;
			continue;
		}
		for (const char *o = argv[i] + 1; *o; o++)
			if (*o == 'p')
				parents = 1;
			else {
				fprintf(stderr, "usage: rmdir [-p] [--ignore-fail-on-non-empty] DIR...\n");
				return 1;
			}
	}
	if (i >= argc) {
		fprintf(stderr, "usage: rmdir [-p] [--ignore-fail-on-non-empty] DIR...\n");
		return 1;
	}
	for (; i < argc; i++) {
		char *p = argv[i], *slash;
		size_t l = strlen(p);
		while (l > 1 && p[l - 1] == '/')
			p[--l] = 0;
		for (;;) {
			if (rmdir(p) < 0) {
				if (!(quiet && (errno == ENOTEMPTY || errno == EEXIST))) {
					fprintf(stderr, "rmdir: %s: %s\n", p, strerror(errno));
					status = 1;
				}
				break;
			}
			if (!parents || !(slash = strrchr(p, '/')) || slash == p)
				break;
			*slash = 0;
			while (slash > p && slash[-1] == '/')
				*--slash = 0;
		}
	}
	return status;
}
