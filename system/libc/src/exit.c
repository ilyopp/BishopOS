#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const char *__progname;

static void (*at_exit[32])(void);
static int n_at_exit;

int atexit(void (*fn)(void))
{
	if (n_at_exit == 32)
		return -1;
	at_exit[n_at_exit++] = fn;
	return 0;
}

void exit(int code)
{
	while (n_at_exit)
		at_exit[--n_at_exit]();
	if (fflush(NULL) && !code) {
		dprintf(2, "%s: write error: %s\n", __progname, strerror(errno));
		code = 1;
	}
	_exit(code);
}
