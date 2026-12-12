#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

#define NAMES_MAX 4096

static char pool[1 << 16];
static char *names[NAMES_MAX];
static unsigned char dirs[NAMES_MAX];
static int all, lng, tty, one, self;
static char *dot[] = { ".", NULL };

static void put_name(const char *name, int dir)
{
	if (tty && dir)
		printf("\033[1;34m%s\033[0m", name);
	else
		printf("%s", name);
}

static void mode_str(unsigned int m, char *s)
{
	int i;
	s[0] = "?pc?d?b?-?l?s???"[(m >> 12) & 15];
	for (i = 0; i < 9; i++)
		s[i + 1] = m & (0400 >> i) ? "rwx"[i % 3] : '-';
	if (m & 04000)
		s[3] = s[3] == 'x' ? 's' : 'S';
	if (m & 02000)
		s[6] = s[6] == 'x' ? 's' : 'S';
	if (m & 01000)
		s[9] = s[9] == 'x' ? 't' : 'T';
	s[10] = 0;
}

static int show_long(const char *path, const char *name)
{
	struct stat st;
	char mode[11], target[4096];
	ssize_t n;

	if (lstat(path, &st) < 0) {
		dprintf(2, "ls: %s: %s\n", path, strerror(errno));
		return 1;
	}
	mode_str(st.st_mode, mode);
	printf("%s %3lu %8ld ", mode, st.st_nlink, st.st_size);
	put_name(name, S_ISDIR(st.st_mode));
	if (S_ISLNK(st.st_mode)) {
		n = readlink(path, target, sizeof target - 1);
		if (n >= 0) {
			target[n] = 0;
			printf(" -> %s", target);
		}
	}
	printf("\n");
	return 0;
}

static void columns(int n)
{
	struct winsize ws;
	int width = 80, max = 0, cols, rows, r, c, i, len;

	if (!tty || one) {
		for (i = 0; i < n; i++)
			printf("%s\n", names[i]);
		return;
	}
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col)
		width = ws.ws_col;
	for (i = 0; i < n; i++) {
		len = strlen(names[i]);
		if (len > max)
			max = len;
	}
	cols = width / (max + 2);
	if (cols < 1)
		cols = 1;
	rows = (n + cols - 1) / cols;
	for (r = 0; r < rows; r++) {
		for (c = 0; c < cols; c++) {
			i = c * rows + r;
			if (i >= n)
				break;
			put_name(names[i], dirs[i]);
			if (i + rows < n)
				printf("%*s", max + 2 - (int)strlen(names[i]), "");
		}
		printf("\n");
	}
}

static void sort(int n)
{
	int i, j;
	char *name;
	unsigned char dir;
	for (i = 1; i < n; i++) {
		name = names[i];
		dir = dirs[i];
		for (j = i; j > 0 && strcmp(names[j - 1], name) > 0; j--) {
			names[j] = names[j - 1];
			dirs[j] = dirs[j - 1];
		}
		names[j] = name;
		dirs[j] = dir;
	}
}

static int list_dir(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char path[4096];
	size_t used = 0, len;
	int n = 0, ret = 0, i;

	if (!d) {
		dprintf(2, "ls: %s: %s\n", dir, strerror(errno));
		return 1;
	}
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' && (!all || (all == 2 && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))))
			continue;
		len = strlen(e->d_name) + 1;
		if (n == NAMES_MAX || used + len > sizeof pool) {
			dprintf(2, "ls: %s: too many entries\n", dir);
			ret = 1;
			break;
		}
		names[n] = memcpy(pool + used, e->d_name, len);
		dirs[n++] = e->d_type == DT_DIR;
		used += len;
	}
	closedir(d);
	sort(n);
	if (!lng) {
		columns(n);
		return ret;
	}
	for (i = 0; i < n; i++) {
		if (snprintf(path, sizeof path, "%s/%s", dir, names[i]) >= (int)sizeof path) {
			dprintf(2, "ls: %s/%s: File name too long\n", dir, names[i]);
			ret = 1;
			continue;
		}
		ret |= show_long(path, names[i]);
	}
	return ret;
}

int main(int argc, char **argv)
{
	struct stat st;
	int i, j, first, nops, ret = 0;

	tty = isatty(1);
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'a')
				all = 1;
			else if (argv[i][j] == 'A')
				all = 2;
			else if (argv[i][j] == 'l')
				lng = 1;
			else if (argv[i][j] == '1')
				one = 1;
			else if (argv[i][j] == 'd')
				self = 1;
			else {
				dprintf(2, "ls: unknown option -%c\n", argv[i][j]);
				return 2;
			}
		}
	}
	nops = argc - i;
	if (nops == 0) {
		if (!self)
			return list_dir(".");
		argv = dot;
		argc = 1;
		i = 0;
	}
	for (first = 1; i < argc; i++) {
		if (stat(argv[i], &st) < 0) {
			dprintf(2, "ls: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
			continue;
		}
		if (!S_ISDIR(st.st_mode) || self) {
			if (lng)
				ret |= show_long(argv[i], argv[i]);
			else
				printf("%s\n", argv[i]);
			continue;
		}
		if (nops > 1)
			printf("%s%s:\n", first ? "" : "\n", argv[i]);
		first = 0;
		ret |= list_dir(argv[i]);
	}
	return ret;
}
