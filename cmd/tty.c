#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char buf[256];
	ssize_t n;
	int silent = argc > 1 && !strcmp(argv[1], "-s");
	if (!isatty(0)) {
		if (!silent)
			puts("not a tty");
		return 1;
	}
	if (silent)
		return 0;
	n = readlink("/proc/self/fd/0", buf, sizeof buf - 1);
	if (n < 0) {
		puts("not a tty");
		return 1;
	}
	buf[n] = 0;
	puts(buf);
	return 0;
}
