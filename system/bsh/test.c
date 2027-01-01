#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

struct te {
	char **v;
	int n;
	int i;
	int raw;
	int err;
	int skip;
	const char *who;
};

static const char *const unops[] = {
	"-e", "-f", "-d", "-r", "-w", "-x", "-s", "-L", "-h", "-b", "-c", "-p",
	"-S", "-z", "-n", "-t", "-v", "-a", "-u", "-g", "-k", "-O", "-G", "-N", "-R", "-o", NULL,
};

static const char *const binops[] = {
	"=", "==", "!=", "<", ">", "=~", "-eq", "-ne", "-lt", "-le", "-gt", "-ge",
	"-nt", "-ot", "-ef", NULL,
};

static int in_list(const char *const *l, const char *s)
{
	for (; *l; l++)
		if (!strcmp(*l, s))
			return 1;
	return 0;
}

static const char *text(struct te *t, int i)
{
	const char *w = t->v[i];
	return t->raw && *w == '\001' ? w + 1 : w;
}

static int tok(struct te *t, int i, const char *s)
{
	const char *w;
	if (i >= t->n)
		return 0;
	w = t->v[i];
	if (t->raw) {
		if (*w == '\001')
			return !strcmp(w + 1, s);
		return !strcmp(s, "!") && !strcmp(w, "!");
	}
	return !strcmp(w, s);
}

static int is_binop(struct te *t, int i)
{
	const char *w = t->v[i];
	if (t->raw && *w == '\001')
		return !strcmp(w + 1, "<") || !strcmp(w + 1, ">");
	return in_list(binops, w);
}

static char *word(struct te *t, int i, int pat)
{
	if (t->skip)
		return xstrdup("");
	if (!t->raw)
		return xstrdup(t->v[i]);
	return pat ? expand_pattern(t->v[i]) : expand_str(t->v[i]);
}

static void error(struct te *t, const char *a, const char *msg)
{
	if (!t->err) {
		if (a)
			sherr("%s%s%s: %s\n", t->who, *t->who ? ": " : "", a, msg);
		else
			sherr("%s%s%s\n", t->who, *t->who ? ": " : "", msg);
	}
	t->err = 1;
}

static long number(struct te *t, const char *s)
{
	const char *p = s;
	long v = 0;
	int neg = 0;
	if (t->raw) {
		if (arith_eval(s, &v) < 0)
			t->err = 1;
		return v;
	}
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '-' || *p == '+')
		neg = *p++ == '-';
	if (*p < '0' || *p > '9') {
		error(t, s, "integer expression expected");
		return 0;
	}
	while (*p >= '0' && *p <= '9')
		v = v * 10 + *p++ - '0';
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p)
		error(t, s, "integer expression expected");
	return neg ? -v : v;
}

static int is_set(const char *a)
{
	char *name, *sub;
	int n;
	if (*a >= '0' && *a <= '9')
		return atoi(a) <= pos_n;
	if (!strchr(a, '['))
		return var_is_set(a);
	if (ref_split(a, &name, &sub) < 0)
		return 0;
	n = sub && arr_kind(name) != 2 && (!strcmp(sub, "@") || !strcmp(sub, "*")) ? arr_count(name) > 0 : ref_peek(a) != NULL;
	free(name);
	free(sub);
	return n;
}

static void trace(struct te *t, const char *a, const char *op, const char *b)
{
	struct sbuf s = { 0 };
	if (!t->raw || !opt_xtrace)
		return;
	sb_puts(&s, "[[ ");
	if (a) {
		sb_puts(&s, *a ? a : "''");
		sb_putc(&s, ' ');
	}
	sb_puts(&s, op);
	sb_putc(&s, ' ');
	sb_puts(&s, *b ? b : "''");
	sb_puts(&s, " ]]");
	trace_line(s.s);
	free(s.s);
}

static int unary(struct te *t, const char *op, const char *a)
{
	struct stat st;
	int ok;
	if (t->skip)
		return 0;
	trace(t, NULL, op, a);
	switch (op[1]) {
	case 'z': return !*a;
	case 'n': return *a != 0;
	case 't': return isatty(atoi(a));
	case 'v': return is_set(a);
	case 'R': return is_name(a) && var_ref(a) && *var_ref(a);
	case 'o': return option_get(a) == 1;
	case 'r': return access(a, R_OK) == 0;
	case 'w': return access(a, W_OK) == 0;
	case 'x': return access(a, X_OK) == 0;
	case 'L':
	case 'h': return lstat(a, &st) == 0 && S_ISLNK(st.st_mode);
	}
	ok = stat(a, &st) == 0;
	switch (op[1]) {
	case 'e':
	case 'a': return ok;
	case 'f': return ok && S_ISREG(st.st_mode);
	case 'd': return ok && S_ISDIR(st.st_mode);
	case 's': return ok && st.st_size > 0;
	case 'b': return ok && S_ISBLK(st.st_mode);
	case 'c': return ok && S_ISCHR(st.st_mode);
	case 'p': return ok && S_ISFIFO(st.st_mode);
	case 'S': return ok && S_ISSOCK(st.st_mode);
	case 'u': return ok && (st.st_mode & 04000);
	case 'g': return ok && (st.st_mode & 02000);
	case 'k': return ok && (st.st_mode & 01000);
	case 'O': return ok && st.st_uid == getuid();
	case 'G': return ok && st.st_gid == getgid();
	case 'N': return ok && (st.st_mtime > st.st_atime || (st.st_mtime == st.st_atime && st.st_mtime_nsec > st.st_atime_nsec));
	}
	(void)t;
	return 0;
}

static int newer(const char *a, const char *b)
{
	struct stat sa, sb;
	int ha = stat(a, &sa) == 0, hb = stat(b, &sb) == 0;
	if (!ha || !hb)
		return ha;
	return sa.st_mtime > sb.st_mtime || (sa.st_mtime == sb.st_mtime && sa.st_mtime_nsec > sb.st_mtime_nsec);
}

static int binary(struct te *t, const char *a, const char *op, const char *b)
{
	struct stat sa, sb;
	struct regex *re;
	int r;

	if (t->skip)
		return 0;
	trace(t, a, op, b);
	if (!strcmp(op, "=") || !strcmp(op, "=="))
		return t->raw ? cond_match(b, a) : !strcmp(a, b);
	if (!strcmp(op, "!="))
		return t->raw ? !cond_match(b, a) : strcmp(a, b) != 0;
	if (!strcmp(op, "<"))
		return strcmp(a, b) < 0;
	if (!strcmp(op, ">"))
		return strcmp(a, b) > 0;
	if (!strcmp(op, "=~")) {
		re = rx_compile(b, RX_EXTENDED | (shopts[SO_NOCASEMATCH] ? RX_ICASE : 0));
		if (!re) {
			t->err = 2;
			return 0;
		}
		{
			int n = rx_groups(re), i;
			const char **sub = calloc(2 * (n + 1), sizeof *sub);
			r = sub ? rx_match(re, a, a, sub) == 1 : rx_exec(re, a);
			var_unset("BASH_REMATCH");
			for (i = 0; r && sub && i <= n; i++) {
				char *v = sub[2 * i] ? strndup(sub[2 * i], sub[2 * i + 1] - sub[2 * i]) : NULL;
				arr_set("BASH_REMATCH", i, NULL, v ? v : "", 0);
				free(v);
			}
			free(sub);
		}
		rx_free(re);
		return r;
	}
	if (!strcmp(op, "-nt"))
		return newer(a, b);
	if (!strcmp(op, "-ot"))
		return newer(b, a);
	if (!strcmp(op, "-ef"))
		return stat(a, &sa) == 0 && stat(b, &sb) == 0 && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
	{
		long x = number(t, a), y = number(t, b);
		if (!strcmp(op, "-eq")) return x == y;
		if (!strcmp(op, "-ne")) return x != y;
		if (!strcmp(op, "-lt")) return x < y;
		if (!strcmp(op, "-le")) return x <= y;
		if (!strcmp(op, "-gt")) return x > y;
		return x >= y;
	}
}

static int expr_or(struct te *t);

static int primary(struct te *t)
{
	char *a, *b;
	const char *op;
	int r;

	if (t->i >= t->n) {
		error(t, NULL, "argument expected");
		return 0;
	}
	if (tok(t, t->i, "(")) {
		t->i++;
		r = expr_or(t);
		if (!tok(t, t->i, ")"))
			error(t, NULL, "`)' expected");
		t->i++;
		return r;
	}
	if (t->i + 2 < t->n && is_binop(t, t->i + 1)) {
		op = text(t, t->i + 1);
		a = word(t, t->i, 0);
		b = word(t, t->i + 2, !strcmp(op, "=") || !strcmp(op, "==") || !strcmp(op, "!="));
		r = binary(t, a, op, b);
		free(a);
		free(b);
		t->i += 3;
		return r;
	}
	if (t->i + 1 < t->n && in_list(unops, t->v[t->i]) && !(t->raw && *t->v[t->i + 1] == '\001')) {
		op = t->v[t->i];
		a = word(t, t->i + 1, 0);
		r = unary(t, op, a);
		free(a);
		t->i += 2;
		return r;
	}
	if (t->raw && *t->v[t->i] == '\001') {
		error(t, NULL, "syntax error in conditional expression");
		return 0;
	}
	a = word(t, t->i, 0);
	if (!t->skip)
		trace(t, NULL, "-n", a);
	r = *a != 0;
	free(a);
	t->i++;
	return r;
}

static int expr_not(struct te *t)
{
	if (tok(t, t->i, "!") && t->i + 1 < t->n) {
		t->i++;
		return !expr_not(t);
	}
	return primary(t);
}

static int expr_and(struct te *t)
{
	int r = expr_not(t), s;
	while (tok(t, t->i, t->raw ? "&&" : "-a")) {
		t->i++;
		t->skip += t->raw && !r;
		s = expr_not(t);
		t->skip -= t->raw && !r;
		r = r && s;
	}
	return r;
}

static int expr_or(struct te *t)
{
	int r = expr_and(t), s;
	while (tok(t, t->i, t->raw ? "||" : "-o")) {
		t->i++;
		t->skip += t->raw && r;
		s = expr_and(t);
		t->skip -= t->raw && r;
		r = r || s;
	}
	return r;
}

static int run(struct te *t)
{
	int r;
	if (!t->n)
		return 1;
	if (!t->raw && t->n == 2 && strcmp(t->v[0], "!") && !in_list(unops, t->v[0])) {
		error(t, t->v[0], "unary operator expected");
		return 2;
	}
	r = expr_or(t);
	if (!t->err && t->i < t->n)
		error(t, t->v[t->i], t->raw ? "syntax error in conditional expression" : "too many arguments");
	if (t->err)
		return 2;
	return !r;
}

int cond_eval(char **items, int n)
{
	struct te t = { items, n, 0, 1, 0, 0, "" };
	return run(&t);
}

int test_eval(int argc, char **argv)
{
	struct te t = { argv + 1, argc - 1, 0, 0, 0, 0, argv[0] };
	if (!strcmp(argv[0], "[")) {
		if (argc < 2 || strcmp(argv[argc - 1], "]")) {
			sherr("[: missing `]'\n");
			return 2;
		}
		t.n--;
	}
	return run(&t);
}
