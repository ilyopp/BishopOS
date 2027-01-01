#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

static char cwd[4096];
static struct strv stack;

static int same_dir(const char *a, const char *b)
{
	struct stat x, y;
	return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

const char *cwd_get(void)
{
	return cwd;
}

void cwd_init(const char *pwd)
{
	if (pwd && *pwd == '/' && strlen(pwd) < sizeof cwd && !strstr(pwd, "/.") && same_dir(pwd, "."))
		strcpy(cwd, pwd);
	else if (!getcwd(cwd, sizeof cwd))
		cwd[0] = 0;
}

static int logical(const char *dir, char *out, size_t cap)
{
	struct stat st;
	const char *p = dir, *e;
	size_t n, len;
	if (*dir == '/')
		strcpy(out, "/");
	else if (*cwd)
		strcpy(out, cwd);
	else
		return -1;
	len = strlen(out);
	while (*p) {
		while (*p == '/')
			p++;
		e = strchr(p, '/');
		n = e ? (size_t)(e - p) : strlen(p);
		if (n == 2 && p[0] == '.' && p[1] == '.') {
			if (stat(out, &st) < 0 || !S_ISDIR(st.st_mode))
				return -1;
			while (len > 1 && out[len - 1] != '/')
				len--;
			if (len > 1)
				len--;
			out[len] = 0;
		} else if (n && !(n == 1 && *p == '.')) {
			if (len + n + 2 > cap)
				return -1;
			if (len > 1)
				out[len++] = '/';
			memcpy(out + len, p, n);
			out[len += n] = 0;
		}
		p += n;
	}
	return 0;
}

static int move_to(const char *dir, int physical)
{
	static char next[sizeof cwd];
	char *old;
	if (physical || logical(dir, next, sizeof next) < 0 || chdir(next) < 0) {
		if (chdir(dir) < 0)
			return -1;
		if (!getcwd(next, sizeof next))
			next[0] = 0;
	}
	strcpy(cwd, next);
	old = xstrdup(var_get("PWD") ? var_get("PWD") : "");
	var_set("OLDPWD", old, 0);
	free(old);
	var_set("PWD", cwd, 0);
	return 0;
}

static int by_cdpath(const char *dir, int physical)
{
	struct sbuf b = { 0 };
	struct stat st;
	char *list, *p, *e;
	int ok = 0;
	if (*dir == '/' || *dir == '.' || !var_get("CDPATH"))
		return 0;
	list = xstrdup(var_get("CDPATH"));
	for (p = list; p && !ok; p = e) {
		e = strchr(p, ':');
		if (e)
			*e++ = 0;
		b.len = 0;
		sb_puts(&b, *p ? p : ".");
		sb_putc(&b, '/');
		sb_puts(&b, dir);
		if (stat(b.s, &st) == 0 && S_ISDIR(st.st_mode) && move_to(b.s, physical) == 0) {
			ok = 1;
			if (*p)
				printf("%s\n", cwd);
		}
	}
	free(b.s);
	free(list);
	return ok;
}

int b_cd(int argc, char **argv)
{
	char *dir;
	const char *from, *c;
	int i = 1, print = 0, physical = option_get("physical"), st = 0;

	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'P' || *c == 'L') {
				physical = *c == 'P';
			} else if (*c != 'e') {
				sherr("cd: -%c: invalid option\n", *c);
				return 2;
			}
		}
	}
	if (argc - i > 1) {
		sherr("cd: too many arguments\n");
		return 2;
	}
	from = i == argc ? var_get("HOME") : !strcmp(argv[i], "-") ? var_get("OLDPWD") : argv[i];
	if (!from) {
		sherr("cd: %s not set\n", i == argc ? "HOME" : "OLDPWD");
		return 1;
	}
	print = i < argc && !strcmp(argv[i], "-");
	if (!*from) {
		if (i == argc)
			return 0;
		sherr("cd: null directory\n");
		return 1;
	}
	dir = xstrdup(from);
	if (!by_cdpath(dir, physical)) {
		if (move_to(dir, physical) < 0) {
			sherr("cd: %s: %s\n", dir, strerror(errno));
			st = 1;
		} else if (print) {
			printf("%s\n", cwd);
		}
	}
	free(dir);
	return st;
}

int b_pwd(int argc, char **argv)
{
	char real[4096];
	int i, physical = option_get("physical");
	for (i = 1; i < argc && argv[i][0] == '-'; i++)
		physical = strchr(argv[i], 'P') != NULL;
	if (!physical && *cwd && same_dir(cwd, ".")) {
		printf("%s\n", cwd);
		return 0;
	}
	if (!getcwd(real, sizeof real)) {
		sherr("pwd: %s\n", strerror(errno));
		return 1;
	}
	printf("%s\n", real);
	return 0;
}

int dirs_count(void)
{
	return stack.n + 1;
}

const char *dirs_entry(int i)
{
	return !i ? cwd : i <= stack.n ? stack.v[stack.n - i] : NULL;
}

static void show(int i, int full)
{
	const char *d = dirs_entry(i), *home = var_get("HOME");
	size_t n = home ? strlen(home) : 0;
	if (!full && n > 1 && !strncmp(d, home, n) && (!d[n] || d[n] == '/'))
		printf("~%s", d + n);
	else
		printf("%s", d);
}

static int show_all(int full, int lines)
{
	int i;
	for (i = 0; i <= stack.n; i++) {
		if (lines == 2)
			printf("%2d  ", i);
		show(i, full);
		putchar(lines ? '\n' : i < stack.n ? ' ' : '\n');
	}
	return 0;
}

static int position(const char *who, const char *s)
{
	char *e;
	long n = strtol(s + 1, &e, 10);
	if (e == s + 1 || *e) {
		sherr("%s: %s: invalid number\n", who, s);
		return -2;
	}
	if (n > stack.n) {
		if (!stack.n)
			sherr("%s: directory stack empty\n", who);
		else
			sherr("%s: %s: directory stack index out of range\n", who, s);
		return -1;
	}
	return *s == '+' ? n : stack.n - n;
}

static void cut(int i)
{
	int k = stack.n - i;
	free(stack.v[k]);
	memmove(&stack.v[k], &stack.v[k + 1], (stack.n - k) * sizeof *stack.v);
	stack.n--;
}

int b_dirs(int argc, char **argv)
{
	int i, at = -1, full = 0, lines = 0;
	const char *c;
	for (i = 1; i < argc; i++) {
		if (argv[i][0] == '+' || (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9')) {
			if ((at = position("dirs", argv[i])) < 0)
				return -at;
			continue;
		}
		if (argv[i][0] != '-') {
			sherr("dirs: %s: invalid option\n", argv[i]);
			return 2;
		}
		for (c = argv[i] + 1; *c; c++) {
			switch (*c) {
			case 'c':
				strv_free(&stack);
				return 0;
			case 'l': full = 1; break;
			case 'p': lines = lines ? lines : 1; break;
			case 'v': lines = 2; break;
			default:
				sherr("dirs: -%c: invalid option\n", *c);
				return 2;
			}
		}
	}
	if (at < 0)
		return show_all(full, lines);
	if (lines == 2)
		printf("%2d  ", at);
	show(at, full);
	putchar('\n');
	return 0;
}

static int go(const char *who, const char *dir)
{
	if (move_to(dir, option_get("physical")) == 0)
		return 0;
	sherr("%s: %s: %s\n", who, dir, strerror(errno));
	return 1;
}

int b_pushd(int argc, char **argv)
{
	char *old, *top;
	int i = 1, at, k, stay = 0;
	if (i < argc && !strcmp(argv[i], "-n")) {
		stay = 1;
		i++;
	}
	if (i < argc && !strcmp(argv[i], "--"))
		i++;
	if (i == argc || argv[i][0] == '+' || (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9')) {
		if (i == argc && !stack.n) {
			sherr("pushd: no other directory\n");
			return 1;
		}
		at = i == argc ? 1 : position("pushd", argv[i]);
		if (at < 0)
			return -at;
		if (!at || stay)
			return show_all(0, 0);
		top = xstrdup(dirs_entry(at));
		old = xstrdup(cwd);
		if (go("pushd", top)) {
			free(top);
			free(old);
			return 1;
		}
		free(top);
		if (i == argc) {
			free(stack.v[stack.n - 1]);
			stack.v[stack.n - 1] = old;
			return show_all(0, 0);
		}
		strv_push(&stack, old);
		for (k = 0; k < at; k++) {
			top = stack.v[stack.n - 1];
			memmove(&stack.v[1], &stack.v[0], (stack.n - 1) * sizeof *stack.v);
			stack.v[0] = top;
		}
		free(stack.v[--stack.n]);
		stack.v[stack.n] = NULL;
		return show_all(0, 0);
	}
	if (argc - i > 1) {
		sherr("pushd: too many arguments\n");
		return 1;
	}
	if (stay) {
		strv_push(&stack, xstrdup(argv[i]));
		return show_all(0, 0);
	}
	old = xstrdup(cwd);
	top = xstrdup(!strcmp(argv[i], "-") && var_get("OLDPWD") ? var_get("OLDPWD") : argv[i]);
	k = go("pushd", top);
	free(top);
	if (k) {
		free(old);
		return 1;
	}
	strv_push(&stack, old);
	return show_all(0, 0);
}

int b_popd(int argc, char **argv)
{
	int i = 1, at = 0, stay = 0;
	if (i < argc && !strcmp(argv[i], "-n")) {
		stay = 1;
		i++;
	}
	if (!stack.n) {
		sherr("popd: directory stack empty\n");
		return 1;
	}
	if (i < argc) {
		if (argv[i][0] != '+' && argv[i][0] != '-') {
			sherr("popd: %s: invalid argument\n", argv[i]);
			return 2;
		}
		if ((at = position("popd", argv[i])) < 0)
			return -at;
	}
	if (!at && !stay && go("popd", dirs_entry(1)))
		return 1;
	cut(at ? at : 1);
	return show_all(0, 0);
}
