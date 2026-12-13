#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char **av;
static int ac, pos;

static void fail(const char *msg)
{
	fprintf(stderr, "expr: %s\n", msg);
	exit(2);
}

static char *dupstr(const char *s)
{
	char *d = strdup(s);
	if (!d)
		fail("out of memory");
	return d;
}

static char *num(long long v)
{
	char buf[32];
	snprintf(buf, sizeof buf, "%lld", v);
	return dupstr(buf);
}

static int isnum(const char *s, long long *v)
{
	char *end;
	if (!*s)
		return 0;
	errno = 0;
	*v = strtoll(s, &end, 10);
	return !*end && !errno && (s[0] != '+');
}

static int truth(const char *s)
{
	long long v;
	return *s && !(isnum(s, &v) && v == 0);
}

static int is(const char *op)
{
	return pos < ac && !strcmp(av[pos], op);
}

static char *e_or(void);

static char *e_prim(void)
{
	char *r;
	if (pos >= ac)
		fail("syntax error");
	if (is("(")) {
		pos++;
		r = e_or();
		if (!is(")"))
			fail("syntax error: expecting ')'");
		pos++;
		return r;
	}
	if (is("+")) {
		pos++;
		if (pos >= ac)
			fail("syntax error");
		return dupstr(av[pos++]);
	}
	if (is("length") && pos + 1 < ac) {
		pos++;
		r = e_prim();
		return num((long long)strlen(r));
	}
	if (is("substr") && pos + 3 < ac) {
		char *s, *p, *l;
		long long i, n, len;
		pos++;
		s = e_prim();
		p = e_prim();
		l = e_prim();
		len = (long long)strlen(s);
		if (!isnum(p, &i) || !isnum(l, &n) || i < 1 || i > len || n < 1)
			return dupstr("");
		if (n > len - i + 1)
			n = len - i + 1;
		s[i - 1 + n] = 0;
		return dupstr(s + i - 1);
	}
	if (is("index") && pos + 2 < ac) {
		char *s, *chars;
		size_t i;
		pos++;
		s = e_prim();
		chars = e_prim();
		for (i = 0; s[i]; i++)
			if (strchr(chars, s[i]))
				return num((long long)i + 1);
		return num(0);
	}
	if (is("match") && pos + 2 < ac) {
		pos++;
		av[pos - 1] = av[pos];
		av[pos] = ":";
		pos--;
		return dupstr(av[pos++]);
	}
	return dupstr(av[pos++]);
}

static char *e_match(void)
{
	char *l = e_prim();
	while (is(":")) {
		char *pat, *full, *r;
		const char *sub[20];
		struct regex *re;
		pos++;
		pat = e_prim();
		if (!(full = malloc(strlen(pat) + 2)))
			fail("out of memory");
		sprintf(full, "^%s", pat);
		if (!(re = rx_compile(full, 0)))
			fail("invalid regular expression");
		if (rx_groups(re) > 9)
			fail("too many groups");
		if (rx_match(re, l, l, sub) > 0)
			r = rx_groups(re) ? (sub[2] ? strndup(sub[2], sub[3] - sub[2]) : dupstr("")) : num(sub[1] - sub[0]);
		else
			r = rx_groups(re) ? dupstr("") : num(0);
		rx_free(re);
		free(full);
		l = r;
	}
	return l;
}

static char *e_mul(void)
{
	char *l = e_match();
	while (is("*") || is("/") || is("%")) {
		char op = av[pos++][0], *r = e_match();
		long long a, b;
		if (!isnum(l, &a) || !isnum(r, &b))
			fail("non-integer argument");
		if (op != '*' && b == 0)
			fail("division by zero");
		l = num(op == '*' ? a * b : op == '/' ? a / b : a % b);
	}
	return l;
}

static char *e_add(void)
{
	char *l = e_mul();
	while (is("+") || is("-")) {
		char op = av[pos++][0], *r = e_mul();
		long long a, b;
		if (!isnum(l, &a) || !isnum(r, &b))
			fail("non-integer argument");
		l = num(op == '+' ? a + b : a - b);
	}
	return l;
}

static char *e_cmp(void)
{
	static const char *ops[] = { "<", "<=", "=", "==", "!=", ">=", ">" };
	char *l = e_add();
	for (;;) {
		int k, c;
		long long a, b;
		char *r;
		for (k = 0; k < 7 && !is(ops[k]); k++)
			;
		if (k == 7)
			return l;
		pos++;
		r = e_add();
		c = isnum(l, &a) && isnum(r, &b) ? (a > b) - (a < b) : strcmp(l, r);
		c = k == 0 ? c < 0 : k == 1 ? c <= 0 : k == 2 || k == 3 ? c == 0 : k == 4 ? c != 0 : k == 5 ? c >= 0 : c > 0;
		l = num(c);
	}
}

static char *e_and(void)
{
	char *l = e_cmp();
	while (is("&")) {
		char *r;
		pos++;
		r = e_cmp();
		if (!truth(l) || !truth(r))
			l = num(0);
	}
	return l;
}

static char *e_or(void)
{
	char *l = e_and();
	while (is("|")) {
		char *r;
		pos++;
		r = e_and();
		if (!truth(l))
			l = truth(r) ? r : num(0);
	}
	return l;
}

int main(int argc, char **argv)
{
	char *r;
	av = argv + 1;
	ac = argc - 1;
	if (ac && !strcmp(av[0], "--")) {
		av++;
		ac--;
	}
	if (!ac)
		fail("missing operand");
	r = e_or();
	if (pos < ac)
		fail("syntax error: unexpected argument");
	puts(r);
	return truth(r) ? 0 : 1;
}
