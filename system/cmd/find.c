#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

enum { T_NOT, T_AND, T_OR, T_NAME, T_INAME, T_PATH, T_TYPE, T_SIZE, T_MTIME, T_MMIN, T_NEWER, T_USER, T_GROUP,
       T_UID, T_PERM, T_EMPTY, T_PRINT, T_PRINT0, T_EXEC, T_EXECPLUS, T_DELETE, T_PRUNE, T_TRUE, T_FALSE, T_LINKS,
       T_INUM, T_REGEXLESS };

struct node {
	int type, cmp;
	long long num;
	const char *str;
	char **argv;
	int argc;
	struct node *a, *b;
	char **batch;
	int nbatch;
};

static char **args;
static int nargs, pos, maxdepth = -1, mindepth, xdev, follow = -1, status, depth_first, pruned;
static time_t now;
static dev_t rootdev;

static void die(const char *msg, const char *arg)
{
	fprintf(stderr, "find: %s%s%s\n", msg, arg ? ": " : "", arg ? arg : "");
	exit(1);
}

static struct node *mk(int type)
{
	struct node *n = calloc(1, sizeof *n);
	if (!n)
		die("out of memory", NULL);
	n->type = type;
	return n;
}

static const char *next(const char *opt)
{
	if (pos >= nargs)
		die("missing argument to", opt);
	return args[pos++];
}

static void number(struct node *n, const char *s)
{
	char *end;
	n->cmp = *s == '+' ? 1 : *s == '-' ? -1 : 0;
	if (n->cmp)
		s++;
	n->num = strtoll(s, &end, 10);
	if (end == s)
		die("bad number", s);
	n->str = end;
}

static struct node *or_expr(void);

static struct node *primary(void)
{
	const char *a;
	struct node *n;
	if (pos >= nargs)
		die("expression expected", NULL);
	a = args[pos++];
	if (!strcmp(a, "(")) {
		n = or_expr();
		if (pos >= nargs || strcmp(args[pos++], ")"))
			die("missing )", NULL);
		return n;
	}
	if (!strcmp(a, "!") || !strcmp(a, "-not")) {
		n = mk(T_NOT);
		n->a = primary();
		return n;
	}
	if (!strcmp(a, "-name") || !strcmp(a, "-iname") || !strcmp(a, "-path") || !strcmp(a, "-wholename")) {
		n = mk(a[1] == 'n' ? T_NAME : a[1] == 'i' ? T_INAME : T_PATH);
		n->str = next(a);
		return n;
	}
	if (!strcmp(a, "-type")) {
		n = mk(T_TYPE);
		n->str = next(a);
		if (strspn(n->str, "fdlbcps,") != strlen(n->str))
			die("unknown type", n->str);
		return n;
	}
	if (!strcmp(a, "-size")) {
		n = mk(T_SIZE);
		number(n, next(a));
		return n;
	}
	if (!strcmp(a, "-mtime") || !strcmp(a, "-mmin") || !strcmp(a, "-links") || !strcmp(a, "-inum") || !strcmp(a, "-uid")) {
		n = mk(a[2] == 't' ? T_MTIME : a[2] == 'm' ? T_MMIN : a[1] == 'l' ? T_LINKS : a[1] == 'i' ? T_INUM : T_UID);
		number(n, next(a));
		return n;
	}
	if (!strcmp(a, "-newer")) {
		struct stat st;
		n = mk(T_NEWER);
		if (stat(next(a), &st) < 0)
			die("cannot stat", args[pos - 1]);
		n->num = (long long)st.st_mtime * 1000000000LL + (long long)st.st_mtime_nsec;
		return n;
	}
	if (!strcmp(a, "-user") || !strcmp(a, "-group")) {
		const char *v = next(a);
		char *end;
		n = mk(a[1] == 'u' ? T_USER : T_GROUP);
		n->num = strtoll(v, &end, 10);
		if (*end || end == v) {
			if (a[1] == 'u') {
				struct passwd *p = getpwnam(v);
				if (!p)
					die("no such user", v);
				n->num = p->pw_uid;
			} else {
				struct group *g = getgrnam(v);
				if (!g)
					die("no such group", v);
				n->num = g->gr_gid;
			}
		}
		return n;
	}
	if (!strcmp(a, "-perm")) {
		const char *v = next(a);
		n = mk(T_PERM);
		n->cmp = *v == '-' ? -1 : *v == '/' ? 1 : 0;
		n->num = strtol(v + (n->cmp != 0), NULL, 8);
		return n;
	}
	if (!strcmp(a, "-exec") || !strcmp(a, "-ok")) {
		n = mk(T_EXEC);
		n->argv = args + pos;
		while (pos < nargs && strcmp(args[pos], ";") && !(strcmp(args[pos], "+") == 0 && pos && !strcmp(args[pos - 1], "{}")))
			pos++;
		if (pos >= nargs)
			die("missing ; or + after", a);
		n->argc = pos - (int)(n->argv - args);
		if (!strcmp(args[pos], "+"))
			n->type = T_EXECPLUS;
		pos++;
		if (!n->argc)
			die("missing command after", a);
		return n;
	}
	if (!strcmp(a, "-maxdepth") || !strcmp(a, "-mindepth")) {
		int v = atoi(next(a));
		if (a[2] == 'a')
			maxdepth = v;
		else
			mindepth = v;
		return mk(T_TRUE);
	}
	if (!strcmp(a, "-xdev") || !strcmp(a, "-mount")) {
		xdev = 1;
		return mk(T_TRUE);
	}
	if (!strcmp(a, "-depth")) {
		depth_first = 1;
		return mk(T_TRUE);
	}
	if (!strcmp(a, "-empty"))
		return mk(T_EMPTY);
	if (!strcmp(a, "-print"))
		return mk(T_PRINT);
	if (!strcmp(a, "-print0"))
		return mk(T_PRINT0);
	if (!strcmp(a, "-delete")) {
		depth_first = 1;
		return mk(T_DELETE);
	}
	if (!strcmp(a, "-prune"))
		return mk(T_PRUNE);
	if (!strcmp(a, "-true"))
		return mk(T_TRUE);
	if (!strcmp(a, "-false"))
		return mk(T_FALSE);
	die("unknown predicate", a);
	return NULL;
}

static struct node *and_expr(void)
{
	struct node *l = primary(), *n;
	while (pos < nargs && strcmp(args[pos], "-o") && strcmp(args[pos], "-or") && strcmp(args[pos], ")") &&
	       strcmp(args[pos], ",")) {
		if (!strcmp(args[pos], "-a") || !strcmp(args[pos], "-and"))
			pos++;
		n = mk(T_AND);
		n->a = l;
		n->b = primary();
		l = n;
	}
	return l;
}

static struct node *or_expr(void)
{
	struct node *l = and_expr(), *n;
	while (pos < nargs && (!strcmp(args[pos], "-o") || !strcmp(args[pos], "-or"))) {
		pos++;
		n = mk(T_OR);
		n->a = l;
		n->b = and_expr();
		l = n;
	}
	return l;
}

static int has_action(struct node *n)
{
	if (!n)
		return 0;
	if (n->type == T_PRINT || n->type == T_PRINT0 || n->type == T_EXEC || n->type == T_EXECPLUS || n->type == T_DELETE)
		return 1;
	return has_action(n->a) || has_action(n->b);
}

static int cmpnum(const struct node *n, long long v)
{
	return n->cmp > 0 ? v > n->num : n->cmp < 0 ? v < n->num : v == n->num;
}

static int run(char **argv)
{
	pid_t pid;
	int st;
	fflush(stdout);
	if ((pid = fork()) < 0)
		return 0;
	if (!pid) {
		execvp(argv[0], argv);
		fprintf(stderr, "find: %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static char *subst(const char *arg, const char *path)
{
	size_t l = strlen(arg) + 1, pl = strlen(path);
	const char *p;
	char *out, *o;
	for (p = arg; (p = strstr(p, "{}")); p += 2)
		l += pl;
	if (!(o = out = malloc(l)))
		die("out of memory", NULL);
	for (p = arg; *p;)
		if (p[0] == '{' && p[1] == '}') {
			memcpy(o, path, pl);
			o += pl;
			p += 2;
		} else
			*o++ = *p++;
	*o = 0;
	return out;
}

static void flush_batch(struct node *n)
{
	char **argv;
	int i, k = 0;
	if (!n->nbatch)
		return;
	if (!(argv = malloc((n->argc + n->nbatch + 1) * sizeof *argv)))
		die("out of memory", NULL);
	for (i = 0; i < n->argc - 1; i++)
		argv[k++] = n->argv[i];
	for (i = 0; i < n->nbatch; i++)
		argv[k++] = n->batch[i];
	argv[k] = NULL;
	if (!run(argv))
		status = 1;
	for (i = 0; i < n->nbatch; i++)
		free(n->batch[i]);
	n->nbatch = 0;
	free(argv);
}

static void flush_all(struct node *n)
{
	if (!n)
		return;
	if (n->type == T_EXECPLUS)
		flush_batch(n);
	flush_all(n->a);
	flush_all(n->b);
}

static int is_empty(const char *path, const struct stat *st)
{
	DIR *d;
	struct dirent *e;
	int empty = 1;
	if (S_ISREG(st->st_mode))
		return st->st_size == 0;
	if (!S_ISDIR(st->st_mode) || !(d = opendir(path)))
		return 0;
	while (empty && (e = readdir(d)))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			empty = 0;
	closedir(d);
	return empty;
}

static int eval(struct node *n, const char *path, const struct stat *st)
{
	const char *base;
	char t;
	int i;
	switch (n->type) {
	case T_NOT: return !eval(n->a, path, st);
	case T_AND: return eval(n->a, path, st) && eval(n->b, path, st);
	case T_OR: return eval(n->a, path, st) || eval(n->b, path, st);
	case T_NAME:
	case T_INAME: {
		size_t l = strlen(path);
		char tmp[4096];
		while (l > 1 && path[l - 1] == '/')
			l--;
		snprintf(tmp, sizeof tmp, "%.*s", (int)l, path);
		base = strrchr(tmp, '/');
		base = base && base[1] ? base + 1 : tmp;
		if (n->type == T_INAME) {
			char pat[1024], name[1024];
			size_t k;
			for (k = 0; n->str[k] && k + 1 < sizeof pat; k++)
				pat[k] = tolower((unsigned char)n->str[k]);
			pat[k] = 0;
			for (k = 0; base[k] && k + 1 < sizeof name; k++)
				name[k] = tolower((unsigned char)base[k]);
			name[k] = 0;
			return !fnmatch(pat, name, 0);
		}
		return !fnmatch(n->str, base, 0);
	}
	case T_PATH: return !fnmatch(n->str, path, 0);
	case T_TYPE:
		t = S_ISREG(st->st_mode) ? 'f' : S_ISDIR(st->st_mode) ? 'd' : S_ISLNK(st->st_mode) ? 'l' : S_ISBLK(st->st_mode) ? 'b' :
		    S_ISCHR(st->st_mode) ? 'c' : S_ISFIFO(st->st_mode) ? 'p' : 's';
		return strchr(n->str, t) != NULL;
	case T_SIZE: {
		long long unit = 512;
		switch (*n->str) {
		case 'c': unit = 1; break;
		case 'w': unit = 2; break;
		case 'k': unit = 1024; break;
		case 'M': unit = 1 << 20; break;
		case 'G': unit = 1 << 30; break;
		}
		return cmpnum(n, (st->st_size + unit - 1) / unit);
	}
	case T_MTIME: return cmpnum(n, (now - (time_t)st->st_mtime) / 86400);
	case T_MMIN: return cmpnum(n, (now - (time_t)st->st_mtime + 59) / 60);
	case T_NEWER: return (long long)st->st_mtime * 1000000000LL + (long long)st->st_mtime_nsec > n->num;
	case T_USER:
	case T_UID: return n->type == T_UID ? cmpnum(n, st->st_uid) : (long long)st->st_uid == n->num;
	case T_GROUP: return (long long)st->st_gid == n->num;
	case T_LINKS: return cmpnum(n, st->st_nlink);
	case T_INUM: return cmpnum(n, st->st_ino);
	case T_PERM: {
		long m = st->st_mode & 07777;
		return n->cmp < 0 ? (m & n->num) == n->num : n->cmp > 0 ? (n->num ? (m & n->num) != 0 : 1) : m == n->num;
	}
	case T_EMPTY: return is_empty(path, st);
	case T_PRINT: puts(path); return 1;
	case T_PRINT0: fputs(path, stdout); putchar(0); return 1;
	case T_DELETE:
		if ((S_ISDIR(st->st_mode) ? rmdir(path) : unlink(path)) < 0 && strcmp(path, ".")) {
			fprintf(stderr, "find: cannot delete %s: %s\n", path, strerror(errno));
			status = 1;
			return 0;
		}
		return 1;
	case T_PRUNE: pruned = 1; return 1;
	case T_TRUE: return 1;
	case T_FALSE: return 0;
	case T_EXEC: {
		char **argv = malloc((n->argc + 1) * sizeof *argv);
		int ok;
		if (!argv)
			die("out of memory", NULL);
		for (i = 0; i < n->argc; i++)
			argv[i] = subst(n->argv[i], path);
		argv[n->argc] = NULL;
		ok = run(argv);
		for (i = 0; i < n->argc; i++)
			free(argv[i]);
		free(argv);
		return ok;
	}
	case T_EXECPLUS:
		if (!(n->nbatch & 255) && !(n->batch = realloc(n->batch, (n->nbatch + 256) * sizeof *n->batch)))
			die("out of memory", NULL);
		if (!(n->batch[n->nbatch++] = strdup(path)))
			die("out of memory", NULL);
		if (n->nbatch >= 4096)
			flush_batch(n);
		return 1;
	}
	return 0;
}

static void walk(struct node *expr, const char *path, int depth, int top)
{
	struct stat st;
	int ok = (follow > 0 || (top && follow == 0) ? stat(path, &st) : lstat(path, &st)) == 0;
	if (!ok && lstat(path, &st) < 0) {
		fprintf(stderr, "find: %s: %s\n", path, strerror(errno));
		status = 1;
		return;
	}
	if (top)
		rootdev = st.st_dev;
	pruned = 0;
	if (!depth_first && depth >= mindepth)
		eval(expr, path, &st);
	if (S_ISDIR(st.st_mode) && !pruned && (maxdepth < 0 || depth < maxdepth) && (!xdev || st.st_dev == rootdev)) {
		DIR *d = opendir(path);
		struct dirent *e;
		if (!d) {
			fprintf(stderr, "find: %s: %s\n", path, strerror(errno));
			status = 1;
		} else {
			char **names = NULL;
			size_t n = 0, i;
			while ((e = readdir(d))) {
				size_t l;
				char *sub;
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				l = strlen(path) + strlen(e->d_name) + 2;
				if (!(sub = malloc(l)) || (!(n & 63) && !(names = realloc(names, (n + 64) * sizeof *names))))
					die("out of memory", NULL);
				snprintf(sub, l, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e->d_name);
				names[n++] = sub;
			}
			closedir(d);
			for (i = 0; i < n; i++) {
				walk(expr, names[i], depth + 1, 0);
				free(names[i]);
			}
			free(names);
		}
	}
	if (depth_first && depth >= mindepth)
		eval(expr, path, &st);
}

int main(int argc, char **argv)
{
	struct node *expr, *n;
	int first = 1, i;
	now = time(NULL);
	while (first < argc && (!strcmp(argv[first], "-L") || !strcmp(argv[first], "-H") || !strcmp(argv[first], "-P"))) {
		follow = argv[first][1] == 'L' ? 1 : argv[first][1] == 'H' ? 0 : -1;
		first++;
	}
	for (i = first; i < argc && (argv[i][0] != '-' || !argv[i][1]) && strcmp(argv[i], "(") && strcmp(argv[i], "!"); i++)
		;
	args = argv + i;
	nargs = argc - i;
	if (nargs) {
		expr = or_expr();
		if (pos < nargs)
			die("unexpected", args[pos]);
	} else
		expr = mk(T_TRUE);
	if (!has_action(expr)) {
		n = mk(T_AND);
		n->a = expr;
		n->b = mk(T_PRINT);
		expr = n;
	}
	if (i == first)
		walk(expr, ".", 0, 1);
	for (; first < i; first++)
		walk(expr, argv[first], 0, 1);
	flush_all(expr);
	return status;
}
