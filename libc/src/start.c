#include <stdlib.h>
#include <unistd.h>

int main(int, char **, char **);
const char *__progname = "";

void __libc_start(long *sp)
{
	int argc = sp[0];
	char **argv = (char **)(sp + 1);
	const char *p;
	environ = argv + argc + 1;
	if (argc > 0 && argv[0]) {
		__progname = argv[0];
		for (p = argv[0]; *p; p++)
			if (*p == '/')
				__progname = p + 1;
	}
	exit(main(argc, argv, environ));
}
