#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int recursive, force, rmdirs, verbose;

static int fail(const char *path)
{
	dprintf(2, "rm: cannot remove '%s': %s\n", path, strerror(errno));
	return 1;
}

static int rm(const char *path)
{
	struct stat st;
	struct dirent *e;
	char sub[4096];
	DIR *d;
	int ret = 0, removed;

	if (lstat(path, &st) < 0)
		return force && errno == ENOENT ? 0 : fail(path);
	if (!S_ISDIR(st.st_mode)) {
		if (unlink(path) < 0)
			return fail(path);
		if (verbose)
			printf("removed '%s'\n", path);
		return 0;
	}
	if (!recursive && rmdirs) {
		if (rmdir(path) < 0)
			return fail(path);
		if (verbose)
			printf("removed directory '%s'\n", path);
		return 0;
	}
	if (!recursive) {
		dprintf(2, "rm: cannot remove '%s': Is a directory\n", path);
		return 1;
	}
	do {
		d = opendir(path);
		if (!d)
			return fail(path);
		removed = 0;
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) >= (int)sizeof sub) {
				dprintf(2, "rm: %s/%s: File name too long\n", path, e->d_name);
				ret = 1;
				continue;
			}
			if (rm(sub))
				ret = 1;
			else
				removed = 1;
		}
		closedir(d);
	} while (removed && !ret);
	if (ret)
		return ret;
	if (rmdir(path) < 0)
		return fail(path);
	if (verbose)
		printf("removed directory '%s'\n", path);
	return ret;
}

static int protected(const char *path)
{
	size_t len = strlen(path);
	const char *base;
	while (len > 0 && path[len - 1] == '/')
		len--;
	if (len == 0)
		return *path != 0;
	for (base = path + len; base > path && base[-1] != '/'; base--)
		;
	len -= base - path;
	return (len == 1 && base[0] == '.') || (len == 2 && base[0] == '.' && base[1] == '.');
}

int main(int argc, char **argv)
{
	int c, i, ret = 0;
	argv[0] = "rm";
	while ((c = getopt(argc, argv, "rRfdv")) != -1) {
		switch (c) {
		case 'r': case 'R': recursive = 1; break;
		case 'f': force = 1; break;
		case 'd': rmdirs = 1; break;
		case 'v': verbose = 1; break;
		default:
			dprintf(2, "Try 'rm --help' for more information.\n");
			return 1;
		}
	}
	if (optind == argc && !force) {
		dprintf(2, "rm: missing operand\nTry 'rm --help' for more information.\n");
		return 1;
	}
	for (i = optind; i < argc; i++) {
		if (protected(argv[i]) && recursive) {
			dprintf(2, "rm: refusing to remove '.' or '..' directory: skipping '%s'\n", argv[i]);
			ret = 1;
			continue;
		}
		ret |= rm(argv[i]);
	}
	return ret;
}
