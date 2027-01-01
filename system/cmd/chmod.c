#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int recursive, verbose, changes, quiet;
static const char *spec;
static mode_t mask;

static int apply(mode_t old, int dir, mode_t *out)
{
	const char *p = spec;
	mode_t mode = old & 07777, who, perm, full;
	int op;
	char c;
	if (*p >= '0' && *p <= '7') {
		mode = 0;
		while (*p >= '0' && *p <= '7' && p - spec < 6)
			mode = mode * 8 + *p++ - '0';
		if (*p || mode > 07777)
			return -1;
		if (dir && p - spec < 5)
			mode |= old & 06000;
		*out = mode;
		return 0;
	}
	for (;;) {
		who = 0;
		for (; strchr("ugoa", *p) && *p; p++)
			who |= *p == 'u' ? 04700 : *p == 'g' ? 02070 : *p == 'o' ? 01007 : 07777;
		if (!*p || !strchr("+-=", *p))
			return -1;
		while (*p && strchr("+-=", *p)) {
			op = *p++;
			perm = 0;
			if (*p && strchr("ugo", *p)) {
				c = *p++;
				perm = (mode >> (c == 'u' ? 6 : c == 'g' ? 3 : 0)) & 7;
				perm *= 0111;
			} else {
				for (; *p && strchr("rwxXst", *p); p++) {
					c = *p;
					perm |= c == 'r' ? 0444 : c == 'w' ? 0222 : c == 'x' ? 0111 :
						c == 's' ? 06000 : c == 't' ? 01000 :
						(dir || (mode & 0111)) ? 0111 : 0;
				}
			}
			full = who ? who : 07777;
			perm &= who ? who : ~mask & 07777;
			if (op == '+')
				mode |= perm;
			else if (op == '-')
				mode &= ~perm;
			else
				mode = (mode & ~(full & (dir ? 01777 : 07777))) | perm;
		}
		if (!*p)
			break;
		if (*p++ != ',')
			return -1;
	}
	*out = mode;
	return 0;
}

static void str(mode_t m, char *s)
{
	strcpy(s, "rwxrwxrwx");
	for (int i = 0; i < 9; i++)
		if (!(m & (0400 >> i)))
			s[i] = '-';
	if (m & 04000)
		s[2] = s[2] == 'x' ? 's' : 'S';
	if (m & 02000)
		s[5] = s[5] == 'x' ? 's' : 'S';
	if (m & 01000)
		s[8] = s[8] == 'x' ? 't' : 'T';
}

static int change(const char *path, int top)
{
	struct stat st;
	struct dirent *e;
	char sub[4096], a[10], b[10];
	mode_t mode;
	DIR *d;
	int ret = 0;
	if ((top ? stat(path, &st) : lstat(path, &st)) < 0) {
		if (!quiet)
			dprintf(2, "chmod: cannot access '%s': %s\n", path, strerror(errno));
		return 1;
	}
	if (S_ISLNK(st.st_mode))
		return 0;
	apply(st.st_mode, S_ISDIR(st.st_mode), &mode);
	if (chmod(path, mode) < 0) {
		if (!quiet)
			dprintf(2, "chmod: changing permissions of '%s': %s\n", path, strerror(errno));
		ret = 1;
	} else if (verbose || (changes && mode != (st.st_mode & 07777))) {
		str(st.st_mode, a);
		str(mode, b);
		if (mode != (st.st_mode & 07777))
			printf("mode of '%s' changed from %04o (%s) to %04o (%s)\n", path, st.st_mode & 07777, a, mode, b);
		else
			printf("mode of '%s' retained as %04o (%s)\n", path, mode, b);
	}
	if (!recursive || !S_ISDIR(st.st_mode))
		return ret;
	d = opendir(path);
	if (!d) {
		if (!quiet)
			dprintf(2, "chmod: cannot read directory '%s': %s\n", path, strerror(errno));
		return 1;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (snprintf(sub, sizeof sub, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e->d_name) >= (int)sizeof sub) {
			if (!quiet)
				dprintf(2, "chmod: '%s/%s': File name too long\n", path, e->d_name);
			ret = 1;
			continue;
		}
		ret |= change(sub, 0);
	}
	closedir(d);
	return ret;
}

int main(int argc, char **argv)
{
	mode_t dummy;
	int i, j, ret = 0, files = 0, opts = 1;
	char *args[argc];
	for (i = 1; i < argc; i++) {
		if (opts && !strcmp(argv[i], "--")) {
			opts = 0;
			continue;
		}
		if (opts && argv[i][0] == '-' && argv[i][1] && strspn(argv[i] + 1, "Rvcf") == strlen(argv[i] + 1)) {
			for (j = 1; argv[i][j]; j++) {
				if (argv[i][j] == 'R')
					recursive = 1;
				else if (argv[i][j] == 'v')
					verbose = 1;
				else if (argv[i][j] == 'c')
					changes = 1;
				else
					quiet = 1;
			}
			continue;
		}
		if (!spec)
			spec = argv[i];
		else
			args[files++] = argv[i];
	}
	if (!spec) {
		dprintf(2, "chmod: missing operand\nTry 'chmod --help' for more information.\n");
		return 1;
	}
	mask = umask(0);
	umask(mask);
	if (apply(0, 0, &dummy) < 0) {
		dprintf(2, "chmod: invalid mode: '%s'\nTry 'chmod --help' for more information.\n", spec);
		return 1;
	}
	if (!files) {
		dprintf(2, "chmod: missing operand after '%s'\nTry 'chmod --help' for more information.\n", spec);
		return 1;
	}
	for (i = 0; i < files; i++)
		ret |= change(args[i], 1);
	return ret;
}
