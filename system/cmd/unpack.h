#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *prog, *cur_name;
static int to_stdout, force, quiet, test, status;
static jmp_buf fail_jmp;
static char fail_msg[512];

static void fail(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(fail_msg, sizeof fail_msg, fmt, ap);
	va_end(ap);
	longjmp(fail_jmp, 1);
}

static void warnx(const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	if (!quiet)
		dprintf(2, "%s: %s\n", prog, msg);
	if (!status)
		status = 2;
}

static int has_suffix(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	return a > b && !strcmp(s + a - b, suffix);
}

static char *new_suffix(const char *name, size_t cut, const char *suffix)
{
	size_t len = strlen(name) - cut;
	char *s = malloc(len + strlen(suffix) + 1);
	if (!s)
		fail("out of memory");
	memcpy(s, name, len);
	strcpy(s + len, suffix);
	return s;
}

static void copy_meta(int fd, const struct stat *st)
{
	struct timespec times[2] = { { st->st_atime, st->st_atime_nsec }, { st->st_mtime, st->st_mtime_nsec } };
	if (!getuid())
		fchown(fd, st->st_uid, st->st_gid);
	fchmod(fd, st->st_mode & 07777);
	utimensat(fd, NULL, times, 0);
}
