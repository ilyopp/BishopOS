#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>

static char dir[64];

static void bye1(void) { printf("atexit 1\n"); }
static void bye2(void) { printf("atexit 2\n"); }

static void path(char *buf, const char *name)
{
	snprintf(buf, 128, "%s/%s", dir, name);
}

int main(void)
{
	char a[128], b[128], buf[64], *r, *end;
	FILE *f;
	long v;
	int c;
	snprintf(dir, sizeof dir, "/tmp/libc-test-%d", (int)getpid());
	mkdir(dir, 0700);
	path(a, "f");
	f = fopen(a, "w+");
	fputs("hello world\n", f);
	printf("tell after write %ld\n", ftell(f));
	fseek(f, 6, SEEK_SET);
	c = fgetc(f);
	printf("char at 6 %c tell %ld\n", c, ftell(f));
	ungetc(c, f);
	printf("tell after ungetc %ld\n", ftell(f));
	fseek(f, -2, SEEK_CUR);
	v = ftell(f);
	c = fgetc(f);
	printf("seek cur %ld %c\n", v, c);
	fseek(f, 0, SEEK_END);
	printf("end %ld\n", ftell(f));
	rewind(f);
	fgets(buf, sizeof buf, f);
	printf("line %s", buf);
	fclose(f);
	f = fopen(a, "a");
	printf("append tell %ld\n", ftell(f));
	fputs("more\n", f);
	printf("append tell %ld\n", ftell(f));
	fclose(f);
	path(b, "g");
	f = fopen(b, "w");
	f = freopen(a, "r", f);
	fgets(buf, sizeof buf, f);
	fgets(buf, sizeof buf, f);
	printf("freopen %s", buf);
	fclose(f);
	path(b, "d");
	mkdir(b, 0700);
	path(b, "l");
	symlink("d/../f", b);
	r = realpath(b, NULL);
	printf("realpath %s\n", r ? r + strlen(dir) : "fail");
	free(r);
	path(b, "nope/x");
	errno = 0;
	r = realpath(b, buf);
	printf("realpath missing %s %d\n", r ? "ok" : "null", errno == ENOENT);
	remove(b);
	path(b, "l"); remove(b);
	path(b, "d"); remove(b);
	path(b, "f"); remove(b);
	path(b, "g"); remove(b);
	printf("rmdir %d\n", remove(dir));
	errno = 0;
	v = strtol("99999999999999999999", &end, 10);
	printf("strtol %ld %d %d\n", v, errno == ERANGE, *end);
	errno = 0;
	v = strtol("-9223372036854775808", NULL, 10);
	printf("strtol min %ld %d\n", v, errno);
	errno = 0;
	v = (long)strtoul("18446744073709551616", NULL, 0);
	printf("strtoul %lu %d\n", (unsigned long)v, errno == ERANGE);
	v = strtol("  -42z", &end, 10);
	printf("strtol hex %ld oct %ld neg %ld\n", strtol("0x1F", NULL, 0), strtol("017", NULL, 0), v);
	printf("end %s\n", end);
	printf("abs %d %ld\n", abs(-5), labs(-7L));
	atexit(bye1);
	atexit(bye2);
	return 0;
}
