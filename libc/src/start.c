#include <stdlib.h>
#include <unistd.h>

int main(int, char **, char **);
const char *__progname = "";

void __libc_init(int argc, char **argv, char **envp)
{
	const char *p;
	environ = envp;
	if (argc > 0 && argv[0]) {
		__progname = argv[0];
		for (p = argv[0]; *p; p++)
			if (*p == '/')
				__progname = p + 1;
	}
}

void __libc_start(long *sp)
{
	int argc = sp[0];
	char **argv = (char **)(sp + 1);
	__libc_init(argc, argv, argv + argc + 1);
	exit(main(argc, argv, environ));
}
