#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int quiet;

static int fail(const char *msg, const char *arg)
{
	if (!quiet)
		dprintf(2, "mktemp: %s '%s'\n", msg, arg);
	return 1;
}

static unsigned long seed_value(void)
{
	unsigned long s = 0;
	struct timespec ts;
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &s, sizeof s) != sizeof s)
			s = 0;
		close(fd);
	}
	clock_gettime(CLOCK_REALTIME, &ts);
	return s ^ (unsigned long)ts.tv_nsec ^ ((unsigned long)ts.tv_sec << 20) ^ ((unsigned long)getpid() << 40);
}

int main(int argc, char **argv)
{
	const char *tmpl = "tmp.XXXXXXXXXX", *dir = NULL, *suffix = "";
	char path[4096], *x, *end;
	int i, mkd = 0, dry = 0, use_dir = 0, tries, xs;
	unsigned long seed;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		char *a = argv[i];
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (a[1] == '-') {
			if (!strcmp(a, "--directory"))
				mkd = 1;
			else if (!strcmp(a, "--dry-run"))
				dry = 1;
			else if (!strcmp(a, "--quiet"))
				quiet = 1;
			else if (!strcmp(a, "--tmpdir"))
				use_dir = 1;
			else if (!strncmp(a, "--tmpdir=", 9)) {
				use_dir = 1;
				dir = a + 9;
			} else if (!strncmp(a, "--suffix=", 9))
				suffix = a + 9;
			else
				return fail("unrecognized option", a);
			continue;
		}
		for (a++; *a; a++) {
			if (*a == 'd')
				mkd = 1;
			else if (*a == 'u')
				dry = 1;
			else if (*a == 't')
				use_dir = 1;
			else if (*a == 'q')
				quiet = 1;
			else if (*a == 'p') {
				use_dir = 1;
				if (a[1])
					dir = a + 1;
				else if (i + 1 < argc)
					dir = argv[++i];
				break;
			} else {
				char o[2] = { *a, 0 };
				return fail("invalid option --", o);
			}
		}
	}
	if (i < argc)
		tmpl = argv[i++];
	else
		use_dir = 1;
	if (i < argc)
		return fail("too many templates; extra operand", argv[i]);
	if (use_dir) {
		if (!dir || !*dir)
			dir = getenv("TMPDIR");
		if (!dir || !*dir)
			dir = "/tmp";
	}
	if ((size_t)snprintf(path, sizeof path, "%s%s%s%s", use_dir ? dir : "", use_dir ? "/" : "", tmpl, suffix) >= sizeof path)
		return fail("template too long:", tmpl);
	end = path + strlen(path) - strlen(suffix);
	if (!*suffix) {
		char *last = strrchr(path, 'X');
		char *slash = strrchr(path, '/');
		if (last && (!slash || last > slash))
			end = last + 1;
	} else if (strchr(suffix, '/'))
		return fail("invalid suffix, contains directory separator:", suffix);
	for (x = end; x > path && x[-1] == 'X'; x--)
		;
	xs = end - x;
	if (xs < 3)
		return fail("too few X's in template", tmpl);
	seed = seed_value();
	for (tries = 0; tries < 10000; tries++) {
		char *p;
		int fd;
		for (p = x; p < end; p++) {
			seed = seed * 6364136223846793005UL + 1442695040888963407UL;
			*p = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"[(seed >> 33) % 62];
		}
		if (dry) {
			struct stat st;
			if (lstat(path, &st) == 0)
				continue;
			puts(path);
			return 0;
		}
		if (mkd) {
			if (mkdir(path, 0700) == 0) {
				puts(path);
				return 0;
			}
		} else {
			fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			if (fd >= 0) {
				close(fd);
				puts(path);
				return 0;
			}
		}
		if (errno != EEXIST)
			break;
	}
	if (!quiet)
		dprintf(2, "mktemp: failed to create %s via template '%s': %s\n", mkd ? "directory" : "file", tmpl,
			strerror(tries == 10000 ? EEXIST : errno));
	return 1;
}
