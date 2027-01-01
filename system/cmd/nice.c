#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>

int main(int argc, char **argv)
{
	int inc = 10, i = 1;
	if (i < argc && !strcmp(argv[i], "-n") && i + 1 < argc) {
		inc = atoi(argv[i + 1]);
		i += 2;
	} else if (i < argc && argv[i][0] == '-' && argv[i][1] && strchr("0123456789-", argv[i][1])) {
		inc = atoi(argv[i] + 1);
		i++;
	}
	if (i >= argc) {
		errno = 0;
		int p = getpriority(PRIO_PROCESS, 0);
		if (p == -1 && errno) {
			perror("nice");
			return 125;
		}
		printf("%d\n", p);
		return 0;
	}
	errno = 0;
	if (nice(inc) == -1 && errno)
		fprintf(stderr, "nice: cannot set niceness: %s\n", strerror(errno));
	execvp(argv[i], argv + i);
	fprintf(stderr, "nice: %s: %s\n", argv[i], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
