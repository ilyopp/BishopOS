#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *classes[] = { "none", "realtime", "best-effort", "idle" };

static int class_of(const char *s)
{
	int i;
	for (i = 0; i < 4; i++)
		if (!strcmp(s, classes[i]))
			return i;
	return isdigit((unsigned char)*s) ? atoi(s) : -1;
}

int main(int argc, char **argv)
{
	int i = 1, cls = -1, level = 4, have_level = 0, quiet = 0;
	long pid = 0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-c") && i + 1 < argc)
			cls = class_of(argv[++i]);
		else if (!strncmp(argv[i], "-c", 2) && argv[i][2])
			cls = class_of(argv[i] + 2);
		else if (!strcmp(argv[i], "-n") && i + 1 < argc) {
			level = atoi(argv[++i]);
			have_level = 1;
		} else if (!strncmp(argv[i], "-n", 2) && argv[i][2]) {
			level = atoi(argv[i] + 2);
			have_level = 1;
		} else if (!strcmp(argv[i], "-p") && i + 1 < argc)
			pid = strtol(argv[++i], NULL, 10);
		else if (!strcmp(argv[i], "-t"))
			quiet = 1;
		else
			goto usage;
	}
	if (cls > 3 || level < 0 || level > 7)
		goto usage;
	if (cls < 0 && !have_level && i == argc) {
		long r = syscall(252, 1, pid);
		if (r < 0) {
			fprintf(stderr, "ionice: %s\n", strerror(errno));
			return 1;
		}
		if ((r >> 13) == 3)
			puts("idle");
		else
			printf("%s: prio %ld\n", classes[r >> 13], r & 7);
		return 0;
	}
	if (cls < 0)
		cls = 2;
	if (syscall(251, 1, pid, cls << 13 | (cls == 3 ? 0 : level)) < 0 && !quiet) {
		fprintf(stderr, "ionice: %s\n", strerror(errno));
		return 1;
	}
	if (i == argc)
		return 0;
	execvp(argv[i], argv + i);
	fprintf(stderr, "ionice: %s: %s\n", argv[i], strerror(errno));
	return errno == ENOENT ? 127 : 126;
usage:
	fprintf(stderr, "usage: ionice [-c CLASS] [-n LEVEL] [-t] [-p PID | COMMAND [ARG]...]\n");
	return 1;
}
