#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

int main(int argc, char **argv)
{
	int i, status = 0, nul = argc > 1 && !strcmp(argv[1], "-0");
	char **e;
	if (argc == 1 + nul) {
		for (e = environ; *e; e++)
			printf("%s%c", *e, nul ? 0 : '\n');
		return 0;
	}
	for (i = 1 + nul; i < argc; i++) {
		const char *v = getenv(argv[i]);
		if (v)
			printf("%s%c", v, nul ? 0 : '\n');
		else
			status = 1;
	}
	return status;
}
