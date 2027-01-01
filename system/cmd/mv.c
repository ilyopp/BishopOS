#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int force, noclobber, interactive, verbose;

static int confirm(const char *path)
{
	char c, first = 0;
	int n = 0;
	dprintf(2, "mv: overwrite '%s'? ", path);
	while (read(0, &c, 1) == 1 && c != '\n')
		if (!n++)
			first = c;
	return first == 'y' || first == 'Y';
}

static int run(char *const argv[])
{
	int status;
	pid_t pid = fork();
	if (pid == 0) {
		execve(argv[0], argv, environ);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &status, 0) < 0)
		return 1;
	return !WIFEXITED(status) || WEXITSTATUS(status) != 0;
}

static int move(const char *src, const char *dst)
{
	struct stat st, dst_st;
	int exists;
	if (lstat(src, &st) < 0) {
		dprintf(2, "mv: cannot stat '%s': %s\n", src, strerror(errno));
		return 1;
	}
	exists = lstat(dst, &dst_st) == 0;
	if (exists) {
		if (dst_st.st_dev == st.st_dev && dst_st.st_ino == st.st_ino) {
			dprintf(2, "mv: '%s' and '%s' are the same file\n", src, dst);
			return 1;
		}
		if (noclobber)
			return 0;
		if ((interactive || (!force && access(dst, W_OK) < 0 && isatty(0))) && !confirm(dst))
			return 0;
		if (S_ISDIR(dst_st.st_mode) && !S_ISDIR(st.st_mode)) {
			dprintf(2, "mv: cannot overwrite directory '%s' with non-directory\n", dst);
			return 1;
		}
		if (!S_ISDIR(dst_st.st_mode) && S_ISDIR(st.st_mode)) {
			dprintf(2, "mv: cannot overwrite non-directory '%s' with directory '%s'\n", dst, src);
			return 1;
		}
	}
	if (rename(src, dst) < 0) {
		if (errno == EINVAL) {
			dprintf(2, "mv: cannot move '%s' to a subdirectory of itself, '%s'\n", src, dst);
			return 1;
		}
		if (errno != EXDEV) {
			dprintf(2, "mv: cannot move '%s' to '%s': %s\n", src, dst, strerror(errno));
			return 1;
		}
		if (exists && (S_ISDIR(dst_st.st_mode) ? rmdir(dst) : unlink(dst)) < 0) {
			dprintf(2, "mv: cannot move '%s' to '%s': %s\n", src, dst, strerror(errno));
			return 1;
		}
		{
			char *cp[] = { "/bin/cp", "-a", "--", (char *)src, (char *)dst, NULL };
			char *rm[] = { "/bin/rm", "-rf", "--", (char *)src, NULL };
			if (run(cp)) {
				dprintf(2, "mv: cannot move '%s' to '%s': %s\n", src, dst, strerror(EXDEV));
				return 1;
			}
			if (run(rm))
				return 1;
		}
	}
	if (verbose)
		printf("renamed '%s' -> '%s'\n", src, dst);
	return 0;
}

int main(int argc, char **argv)
{
	struct stat st;
	char path[4096];
	const char *dst, *b;
	size_t len;
	int c, i, n, ret = 0;
	argv[0] = "mv";
	while ((c = getopt(argc, argv, "finv")) != -1) {
		switch (c) {
		case 'f': force = 1; noclobber = interactive = 0; break;
		case 'i': interactive = 1; noclobber = force = 0; break;
		case 'n': noclobber = 1; interactive = force = 0; break;
		case 'v': verbose = 1; break;
		default:
			dprintf(2, "Try 'mv --help' for more information.\n");
			return 1;
		}
	}
	n = argc - optind;
	if (n < 1) {
		dprintf(2, "mv: missing file operand\nTry 'mv --help' for more information.\n");
		return 1;
	}
	if (n < 2) {
		dprintf(2, "mv: missing destination file operand after '%s'\nTry 'mv --help' for more information.\n", argv[optind]);
		return 1;
	}
	dst = argv[argc - 1];
	if (stat(dst, &st) < 0 || !S_ISDIR(st.st_mode)) {
		if (n > 2) {
			dprintf(2, "mv: target '%s': Not a directory\n", dst);
			return 1;
		}
		return move(argv[optind], dst);
	}
	for (i = optind; i < argc - 1; i++) {
		len = strlen(argv[i]);
		while (len > 1 && argv[i][len - 1] == '/')
			len--;
		for (b = argv[i] + len; b > argv[i] && b[-1] != '/'; b--)
			;
		snprintf(path, sizeof path, "%s%s%.*s", dst, dst[strlen(dst) - 1] == '/' ? "" : "/", (int)(len - (b - argv[i])), b);
		ret |= move(argv[i], path);
	}
	return ret;
}
