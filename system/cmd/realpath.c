#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int resolve(const char *name, char *out)
{
	char *slash = strrchr(name, '/'), dir[PATH_MAX], buf[PATH_MAX];
	if (realpath(name, out))
		return 0;
	if (errno != ENOENT || (slash && !slash[1]))
		return -1;
	if (snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - name) + (slash == name) : 1, slash ? name : ".") >= (int)sizeof dir ||
	    !realpath(dir, buf))
		return -1;
	if (snprintf(out, PATH_MAX, "%s%s%s", buf, strcmp(buf, "/") ? "/" : "", slash ? slash + 1 : name) >= PATH_MAX) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

static void relative(const char *base, const char *path)
{
	size_t i = 0, same = 0;
	const char *p;
	int any = 0;
	base += !strcmp(base, "/");
	path += !strcmp(path, "/");
	for (;; i++) {
		if ((!base[i] || base[i] == '/') && (!path[i] || path[i] == '/'))
			same = i;
		if (!base[i] || base[i] != path[i])
			break;
	}
	for (p = base + same; *p; p++)
		if (*p == '/')
			printf("%s..", any++ ? "/" : "");
	if (path[same])
		printf("%s%s", any++ ? "/" : "", path + same + 1);
	puts(any ? "" : ".");
}

int main(int argc, char **argv)
{
	char buf[PATH_MAX], base[PATH_MAX], *from = NULL;
	int i, status = 0, quiet = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "-q"))
			quiet = 1;
		else if (!strncmp(argv[i], "--relative-to=", 14))
			from = argv[i] + 14;
		else {
			fprintf(stderr, "usage: realpath [-q] [--relative-to=DIR] FILE...\n");
			return 1;
		}
	}
	if (from && resolve(from, base) < 0) {
		if (!quiet)
			fprintf(stderr, "realpath: %s: %s\n", from, strerror(errno));
		return 1;
	}
	for (; i < argc; i++) {
		if (resolve(argv[i], buf) < 0) {
			if (!quiet)
				fprintf(stderr, "realpath: %s: %s\n", argv[i], strerror(errno));
			status = 1;
		} else if (from)
			relative(base, buf);
		else
			puts(buf);
	}
	return status;
}
