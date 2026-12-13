#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	char buf[PATH_MAX];
	int i, status = 0, quiet = argc > 1 && !strcmp(argv[1], "-q");
	for (i = 1 + quiet; i < argc; i++) {
		char *slash = strrchr(argv[i], '/'), dir[PATH_MAX];
		if (realpath(argv[i], buf))
			puts(buf);
		else if (errno == ENOENT && (!slash || slash[1]) &&
			 snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - argv[i]) + (slash == argv[i]) : 1,
				  slash ? argv[i] : ".") < (int)sizeof dir &&
			 realpath(dir, buf))
			printf("%s%s%s\n", buf, strcmp(buf, "/") ? "/" : "", slash ? slash + 1 : argv[i]);
		else {
			if (!quiet)
				fprintf(stderr, "realpath: %s: %s\n", argv[i], strerror(errno));
			status = 1;
		}
	}
	return status;
}
