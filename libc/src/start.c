#include <unistd.h>

int main(int, char **, char **);

void __libc_start(long *sp)
{
	int argc = sp[0];
	char **argv = (char **)(sp + 1);
	environ = argv + argc + 1;
	_exit(main(argc, argv, environ));
}
