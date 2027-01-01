#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

struct ent {
	char *name;
	char *path;
	struct stat st;
	int ok;
};

static int all, lng, tty, one, self, numeric, human, bytime, bysize, rev, recurse, classify, inode;
static time_t now;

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

static const char *color(const struct ent *e)
{
	mode_t m = e->st.st_mode;
	if (!tty || !e->ok)
		return NULL;
	if (S_ISDIR(m))
		return "1;34";
	if (S_ISLNK(m))
		return "1;36";
	if (S_ISCHR(m) || S_ISBLK(m))
		return "1;33";
	if (S_ISFIFO(m) || S_ISSOCK(m))
		return "35";
	if (m & 0111)
		return "1;32";
	return NULL;
}

static char suffix(const struct ent *e)
{
	mode_t m = e->st.st_mode;
	if (!classify || !e->ok)
		return 0;
	if (S_ISDIR(m))
		return '/';
	if (S_ISLNK(m))
		return lng ? 0 : '@';
	if (S_ISFIFO(m))
		return '|';
	if (S_ISSOCK(m))
		return '=';
	if (m & 0111)
		return '*';
	return 0;
}

static int put_name(const struct ent *e)
{
	const char *c = color(e);
	char s = suffix(e);
	if (c)
		printf("\033[%sm%s\033[0m", c, e->name);
	else
		printf("%s", e->name);
	if (s)
		putchar(s);
	return strlen(e->name) + !!s;
}

static void size_str(const struct ent *e, char *buf, size_t n)
{
	double v = e->st.st_size;
	int u = 0;
	if (S_ISCHR(e->st.st_mode) || S_ISBLK(e->st.st_mode)) {
		snprintf(buf, n, "%u, %u", (unsigned)(e->st.st_rdev >> 8 & 0xfff), (unsigned)((e->st.st_rdev & 0xff) | (e->st.st_rdev >> 12 & 0xfff00)));
		return;
	}
	if (!human || v < 1024) {
		snprintf(buf, n, "%lld", (long long)e->st.st_size);
		return;
	}
	while (v >= 1024 && u < 6) {
		v /= 1024;
		u++;
	}
	if (v < 10)
		snprintf(buf, n, "%.1f%c", (double)((long long)(v * 10 + 0.999)) / 10, " KMGTPE"[u]);
	else
		snprintf(buf, n, "%lld%c", (long long)(v + 0.999), " KMGTPE"[u]);
	if (buf[0] == '1' && buf[1] == '0' && buf[2] == '.')
		snprintf(buf, n, "10%c", " KMGTPE"[u]);
}

static void owner(char *buf, size_t n, unsigned id, int group)
{
	struct passwd *p;
	struct group *g;
	if (!numeric && !group && (p = getpwuid(id))) {
		snprintf(buf, n, "%s", p->pw_name);
		return;
	}
	if (!numeric && group && (g = getgrgid(id))) {
		snprintf(buf, n, "%s", g->gr_name);
		return;
	}
	snprintf(buf, n, "%u", id);
}

static void show_long(struct ent *v, int n, int total)
{
	char mode[11], u[64], g[64], sz[32], date[32], target[4096];
	int wl = 1, wu = 1, wg = 1, ws = 1, wi = 1, i, len;
	long long blocks = 0;
	struct tm tm;
	time_t t;
	ssize_t k;

	for (i = 0; i < n; i++) {
		if (!v[i].ok)
			continue;
		blocks += v[i].st.st_blocks;
		if ((len = snprintf(u, sizeof u, "%lu", (unsigned long)v[i].st.st_nlink)) > wl)
			wl = len;
		if ((len = snprintf(u, sizeof u, "%lu", (unsigned long)v[i].st.st_ino)) > wi)
			wi = len;
		owner(u, sizeof u, v[i].st.st_uid, 0);
		if ((len = strlen(u)) > wu)
			wu = len;
		owner(g, sizeof g, v[i].st.st_gid, 1);
		if ((len = strlen(g)) > wg)
			wg = len;
		size_str(&v[i], sz, sizeof sz);
		if ((len = strlen(sz)) > ws)
			ws = len;
	}
	if (total) {
		if (human) {
			struct ent t = { .st.st_size = blocks * 512 };
			size_str(&t, sz, sizeof sz);
			printf("total %s\n", sz);
		} else
			printf("total %lld\n", blocks / 2);
	}
	for (i = 0; i < n; i++) {
		struct stat *st = &v[i].st;
		if (!v[i].ok)
			continue;
		mode_str(st->st_mode, mode);
		owner(u, sizeof u, st->st_uid, 0);
		owner(g, sizeof g, st->st_gid, 1);
		size_str(&v[i], sz, sizeof sz);
		t = st->st_mtime;
		localtime_r(&t, &tm);
		strftime(date, sizeof date, t > now - 15778476 && t < now + 3600 ? "%b %e %H:%M" : "%b %e  %Y", &tm);
		if (inode)
			printf("%*lu ", wi, (unsigned long)st->st_ino);
		printf("%s %*lu %-*s %-*s %*s %s ", mode, wl, (unsigned long)st->st_nlink, wu, u, wg, g, ws, sz, date);
		put_name(&v[i]);
		if (S_ISLNK(st->st_mode) && (k = readlink(v[i].path, target, sizeof target - 1)) >= 0) {
			target[k] = 0;
			printf(" -> %s", target);
		}
		putchar('\n');
	}
}

static void columns(struct ent *v, int n)
{
	struct winsize ws;
	int width = 80, max = 0, cols, rows, r, c, i, len, wi = 0;
	char num[32];

	for (i = 0; i < n; i++) {
		len = strlen(v[i].name) + !!suffix(&v[i]);
		if (len > max)
			max = len;
		if (inode && (len = snprintf(num, sizeof num, "%lu", (unsigned long)v[i].st.st_ino)) > wi)
			wi = len;
	}
	if (inode)
		max += wi + 1;
	if (!tty || one) {
		for (i = 0; i < n; i++) {
			if (inode)
				printf("%*lu ", wi, (unsigned long)v[i].st.st_ino);
			put_name(&v[i]);
			putchar('\n');
		}
		return;
	}
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col)
		width = ws.ws_col;
	cols = width / (max + 2);
	if (cols < 1)
		cols = 1;
	rows = (n + cols - 1) / cols;
	for (r = 0; r < rows; r++) {
		for (c = 0; c < cols; c++) {
			i = c * rows + r;
			if (i >= n)
				break;
			len = inode ? printf("%*lu ", wi, (unsigned long)v[i].st.st_ino) : 0;
			len += put_name(&v[i]);
			if (i + rows < n)
				printf("%*s", max + 2 - len, "");
		}
		putchar('\n');
	}
}

static int cmp(const void *a, const void *b)
{
	const struct ent *x = a, *y = b;
	int r = 0;
	if (bysize && x->st.st_size != y->st.st_size)
		r = x->st.st_size > y->st.st_size ? -1 : 1;
	else if (bytime && x->st.st_mtime != y->st.st_mtime)
		r = x->st.st_mtime > y->st.st_mtime ? -1 : 1;
	else if (bytime && x->st.st_mtime_nsec != y->st.st_mtime_nsec)
		r = x->st.st_mtime_nsec > y->st.st_mtime_nsec ? -1 : 1;
	else
		r = strcmp(x->name, y->name);
	return rev ? -r : r;
}

static int fill(struct ent *e, const char *path, const char *name, int follow)
{
	e->path = strdup(path);
	e->name = strdup(name);
	if (!e->path || !e->name) {
		dprintf(2, "ls: out of memory\n");
		exit(2);
	}
	e->ok = (follow ? stat(path, &e->st) : lstat(path, &e->st)) == 0;
	if (!e->ok)
		dprintf(2, "ls: %s: %s\n", path, strerror(errno));
	return !e->ok;
}

static void show(struct ent *v, int n, int total)
{
	qsort(v, n, sizeof *v, cmp);
	if (lng)
		show_long(v, n, total);
	else
		columns(v, n);
}

static void release(struct ent *v, int n)
{
	while (n--) {
		free(v[n].name);
		free(v[n].path);
	}
	free(v);
}

static int list_dir(const char *dir, int title, int *first)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	struct ent *v = NULL, *nv;
	char *path;
	int n = 0, cap = 0, ret = 0, i;

	if (title)
		printf("%s%s:\n", *first ? "" : "\n", dir);
	*first = 0;
	if (!d) {
		dprintf(2, "ls: %s: %s\n", dir, strerror(errno));
		return 1;
	}
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' && (!all || (all == 2 && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))))
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			if (!(nv = realloc(v, cap * sizeof *v))) {
				dprintf(2, "ls: out of memory\n");
				exit(2);
			}
			v = nv;
		}
		if (!(path = malloc(strlen(dir) + strlen(e->d_name) + 2))) {
			dprintf(2, "ls: out of memory\n");
			exit(2);
		}
		sprintf(path, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name);
		ret |= fill(&v[n++], path, e->d_name, 0);
		free(path);
	}
	closedir(d);
	show(v, n, 1);
	for (i = 0; recurse && i < n; i++)
		if (v[i].ok && S_ISDIR(v[i].st.st_mode) && strcmp(v[i].name, ".") && strcmp(v[i].name, ".."))
			ret |= list_dir(v[i].path, 1, first);
	release(v, n);
	return ret;
}

int main(int argc, char **argv)
{
	struct ent *files, *dirs;
	int i, j, nf = 0, nd = 0, first = 1, ret = 0, end = 0;
	char *dot[] = { ".", NULL };

	tty = isatty(1);
	now = time(NULL);
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] && !end; i++) {
		if (!strcmp(argv[i], "--")) {
			end = 1;
			break;
		}
		for (j = 1; argv[i][j]; j++) {
			switch (argv[i][j]) {
			case 'a': all = 1; break;
			case 'A': all = 2; break;
			case 'l': lng = 1; break;
			case 'n': lng = numeric = 1; break;
			case 'h': human = 1; break;
			case 't': bytime = 1; break;
			case 'S': bysize = 1; break;
			case 'r': rev = 1; break;
			case 'R': recurse = 1; break;
			case 'F': classify = 1; break;
			case 'i': inode = 1; break;
			case '1': one = 1; break;
			case 'C': tty = 1; one = 0; break;
			case 'd': self = 1; break;
			default:
				dprintf(2, "ls: unknown option -%c\nusage: ls [-1AFRSadhilnrt] [file...]\n", argv[i][j]);
				return 2;
			}
		}
	}
	i += end;
	if (i == argc) {
		argv = dot;
		argc = 1;
		i = 0;
	}
	files = calloc(argc, sizeof *files);
	dirs = calloc(argc, sizeof *dirs);
	if (!files || !dirs)
		return 2;
	for (j = i; j < argc; j++) {
		struct ent e;
		if (fill(&e, argv[j], argv[j], 0)) {
			free(e.name);
			free(e.path);
			ret = 1;
			continue;
		}
		if (S_ISLNK(e.st.st_mode) && !lng && !classify && !self) {
			struct stat t;
			if (stat(argv[j], &t) == 0)
				e.st = t;
		}
		if (S_ISDIR(e.st.st_mode) && !self)
			dirs[nd++] = e;
		else
			files[nf++] = e;
	}
	if (nf) {
		show(files, nf, 0);
		first = 0;
		if (nd)
			putchar('\n');
		first = 1;
	}
	qsort(dirs, nd, sizeof *dirs, cmp);
	for (j = 0; j < nd; j++)
		ret |= list_dir(dirs[j].path, nf + nd > 1 || recurse, &first);
	release(files, nf);
	release(dirs, nd);
	fflush(stdout);
	return ret ? (ret & 2 ? 2 : 1) : 0;
}
