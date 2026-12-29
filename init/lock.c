#define _GNU_SOURCE
#include <errno.h>
#include <spawn.h>
#include <sys/wait.h>
#include "lock.h"

int bishop_lock_draw(unsigned int *px, int w, int h, int dots, int ask, int wrong, int caps, int over, int open)
{
	static int ready;
	int busy;
	if (!ready++)
		lock_setup();
	busy = greet_busy();
	lock_page(px, w, h, dots, ask, wrong ? NOTE_WRONG : caps ? NOTE_CAPS : NOTE_NONE, over, open);
	return busy || greet_busy();
}

int bishop_lock_news(void)
{
	static long minute;
	long now = time(NULL) / 60;
	int changed = greet_sense() || now != minute;
	minute = now;
	return changed;
}

int bishop_lock_over(double w, double h, double x, double y)
{
	return lock_over(w, h, x, y);
}

int bishop_lock_open(void)
{
	extern char **environ;
	struct passwd *pw = getpwuid(getuid());
	char *args[] = { "check", pw ? pw->pw_name : "", "open", NULL };
	int status = -1;
	pid_t pid, got;
	if (posix_spawn(&pid, "/usr/lib/pam/check", NULL, NULL, args, environ))
		return 0;
	while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
		;
	return got == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}
