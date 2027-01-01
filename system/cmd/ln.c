#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int sym, force, noderef, verbose;

static int make(const char *target, const char *path)
{
	struct stat st, dst;
	if (!sym && lstat(target, &st) < 0) {
		dprintf(2, "ln: failed to access '%s': %s\n", target, strerror(errno));
		return 1;
	}
	if (!sym && S_ISDIR(st.st_mode)) {
		dprintf(2, "ln: %s: hard link not allowed for directory\n", target);
		return 1;
	}
	if (force && lstat(path, &dst) == 0 && !S_ISDIR(dst.st_mode)) {
		if (!sym && dst.st_dev == st.st_dev && dst.st_ino == st.st_ino && (dst.st_nlink == 1 || !strcmp(target, path))) {
			dprintf(2, "ln: '%s' and '%s' are the same file\n", target, path);
			return 1;
		}
		unlink(path);
	}
	if ((sym ? symlink(target, path) : link(target, path)) < 0) {
		if (sym)
			dprintf(2, "ln: failed to create symbolic link '%s': %s\n", path, strerror(errno));
		else
			dprintf(2, "ln: failed to create hard link '%s' => '%s': %s\n", path, target, strerror(errno));
		return 1;
	}
	if (verbose)
		printf("'%s' %s '%s'\n", path, sym ? "->" : "=>", target);
	return 0;
}

static int is_dir(const char *path)
{
	struct stat st;
	if (noderef && lstat(path, &st) == 0 && S_ISLNK(st.st_mode))
		return 0;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int main(int argc, char **argv)
{
	char path[4096];
	const char *dir, *b;
	size_t len;
	int c, i, n, ret = 0;
	argv[0] = "ln";
	while ((c = getopt(argc, argv, "sfnv")) != -1) {
		switch (c) {
		case 's': sym = 1; break;
		case 'f': force = 1; break;
		case 'n': noderef = 1; break;
		case 'v': verbose = 1; break;
		default:
			dprintf(2, "Try 'ln --help' for more information.\n");
			return 1;
		}
	}
	n = argc - optind;
	if (n < 1) {
		dprintf(2, "ln: missing file operand\nTry 'ln --help' for more information.\n");
		return 1;
	}
	if (n == 2 && !is_dir(argv[argc - 1]))
		return make(argv[optind], argv[optind + 1]);
	dir = n == 1 ? "." : argv[argc - 1];
	if (n > 2 && !is_dir(dir)) {
		dprintf(2, "ln: target '%s': Not a directory\n", dir);
		return 1;
	}
	for (i = optind; i < (n == 1 ? argc : argc - 1); i++) {
		len = strlen(argv[i]);
		while (len > 1 && argv[i][len - 1] == '/')
			len--;
		for (b = argv[i] + len; b > argv[i] && b[-1] != '/'; b--)
			;
		snprintf(path, sizeof path, "%s%s%.*s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", (int)(len - (b - argv[i])), b);
		ret |= make(argv[i], path);
	}
	return ret;
}
