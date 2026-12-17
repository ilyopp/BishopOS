#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsh.h"

struct ax {
	const char *p;
	const char *expr;
	int skip;
	int depth;
	jmp_buf jb;
};

static long assign_op(struct ax *x, int lvl);

static void fail(struct ax *x, const char *msg)
{
	sherr("%s: %s (error token is \"%s\")\n", x->expr, msg, x->p);
	longjmp(x->jb, 1);
}

static void ws(struct ax *x)
{
	while (*x->p == ' ' || *x->p == '\t' || *x->p == '\n')
		x->p++;
}

static int eat(struct ax *x, const char *op)
{
	size_t n = strlen(op);
	ws(x);
	if (strncmp(x->p, op, n))
		return 0;
	if (n == 1 && strchr("&|<>=!", *op) && x->p[1] == '=' && *op != '=' && *op != '!')
		return 0;
	if (n == 1 && (*op == '&' || *op == '|' || *op == '<' || *op == '>' || *op == '+' || *op == '-' || *op == '*') && x->p[1] == *op)
		return 0;
	if (n == 1 && strchr("+-*/%^", *op) && x->p[1] == '=')
		return 0;
	if (n == 1 && *op == '=' && x->p[1] == '=')
		return 0;
	if (n == 1 && *op == '!' && x->p[1] == '=')
		return 0;
	if (n == 2 && (!strcmp(op, "<<") || !strcmp(op, ">>") || !strcmp(op, "**")) && x->p[2] == '=')
		return 0;
	x->p += n;
	return 1;
}

static long parse_num(struct ax *x, const char *s, const char **end)
{
	long v = 0, base = 10, d;
	const char *p = s;
	if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (*p == '0') {
		base = 8;
	}
	for (;; p++) {
		if (*p >= '0' && *p <= '9')
			d = *p - '0';
		else if (*p >= 'a' && *p <= 'z')
			d = *p - 'a' + 10;
		else if (*p >= 'A' && *p <= 'Z')
			d = *p - 'A' + 10;
		else if (*p == '#' && base == 10 && p > s) {
			base = v;
			v = 0;
			if (base < 2 || base > 36)
				fail(x, "invalid arithmetic base");
			continue;
		} else
			break;
		if (d >= base)
			fail(x, "value too great for base");
		v = v * base + d;
	}
	*end = p;
	return v;
}

static long var_value_of(struct ax *x, const char *name, const char *v);

static struct strv held;

static long var_value(struct ax *x, const char *name)
{
	const char *v;
	char *owned = NULL;
	long r;
	if (strchr(name, '[')) {
		if (x->skip)
			return 0;
		owned = ref_get(name);
		if (exp_failed)
			longjmp(x->jb, 1);
		v = owned;
		strv_push(&held, owned);
	} else {
		v = var_get(name);
	}
	r = var_value_of(x, name, v);
	if (strchr(name, '['))
		free(held.v[--held.n]);
	return r;
}

static long var_value_of(struct ax *x, const char *name, const char *v)
{
	const char *end;
	struct ax sub;
	long r;
	if (!v || !*v) {
		if (opt_nounset && !v) {
			sherr("%s: unbound variable\n", name);
			longjmp(x->jb, 1);
		}
		return 0;
	}
	while (*v == ' ' || *v == '\t')
		v++;
	if ((*v >= '0' && *v <= '9') || *v == '-') {
		int neg = *v == '-';
		const char *s = neg ? v + 1 : v;
		if (*s >= '0' && *s <= '9') {
			r = parse_num(x, s, &end);
			while (*end == ' ' || *end == '\t')
				end++;
			if (!*end)
				return neg ? -r : r;
		}
	}
	if (x->depth > 32)
		fail(x, "expression recursion level exceeded");
	sub.p = v;
	sub.expr = v;
	sub.skip = x->skip;
	sub.depth = x->depth + 1;
	memcpy(sub.jb, x->jb, sizeof sub.jb);
	r = assign_op(&sub, 0);
	ws(&sub);
	if (*sub.p)
		fail(&sub, "syntax error in expression");
	return r;
}

static void store(struct ax *x, const char *name, long v)
{
	char buf[32];
	if (x->skip)
		return;
	snprintf(buf, sizeof buf, "%ld", v);
	if ((strchr(name, '[') ? ref_set(name, buf, 0) : var_set(name, buf, 0)) < 0)
		longjmp(x->jb, 1);
}

static char *ident(struct ax *x)
{
	int n;
	ws(x);
	n = name_len(x->p);
	if (!n)
		return NULL;
	if (x->p[n] == '[') {
		int depth = 0, i;
		for (i = n + 1; x->p[i]; i++) {
			if (x->p[i] == '[')
				depth++;
			else if (x->p[i] == ']' && depth-- == 0)
				return xstrndup(x->p, i + 1);
		}
		fail(x, "bad array subscript");
	}
	return xstrndup(x->p, n);
}

static long unary(struct ax *x);

static long primary(struct ax *x)
{
	long v;
	char *name;
	const char *end;

	ws(x);
	if (eat(x, "(")) {
		if (++x->depth > 200)
			fail(x, "expression recursion level exceeded");
		v = assign_op(x, 0);
		x->depth--;
		if (!eat(x, ")"))
			fail(x, "missing `)'");
		return v;
	}
	if (*x->p >= '0' && *x->p <= '9') {
		v = parse_num(x, x->p, &end);
		x->p = end;
		return v;
	}
	name = ident(x);
	if (!name)
		fail(x, *x->p ? "syntax error: operand expected" : "syntax error: operand expected");
	x->p += strlen(name);
	v = var_value(x, name);
	ws(x);
	if (!strncmp(x->p, "++", 2) || !strncmp(x->p, "--", 2)) {
		store(x, name, x->p[0] == '+' ? v + 1 : v - 1);
		x->p += 2;
	}
	free(name);
	return v;
}

static long unary(struct ax *x)
{
	char *name;
	long v;
	int inc;

	ws(x);
	if (!strncmp(x->p, "++", 2) || !strncmp(x->p, "--", 2)) {
		inc = x->p[0] == '+';
		x->p += 2;
		name = ident(x);
		if (!name)
			fail(x, "syntax error: operand expected");
		x->p += strlen(name);
		v = var_value(x, name) + (inc ? 1 : -1);
		store(x, name, v);
		free(name);
		return v;
	}
	if (eat(x, "-"))
		return -unary(x);
	if (eat(x, "+"))
		return unary(x);
	if (eat(x, "!"))
		return !unary(x);
	if (eat(x, "~"))
		return ~unary(x);
	return primary(x);
}

static long power(struct ax *x)
{
	long b = unary(x), e, r = 1;
	if (!eat(x, "**"))
		return b;
	e = power(x);
	if (e < 0)
		fail(x, "exponent less than 0");
	while (e-- > 0)
		r *= b;
	return r;
}

static long binary(struct ax *x, int lvl)
{
	static const char *const ops[][5] = {
		{ "||" }, { "&&" }, { "|" }, { "^" }, { "&" }, { "==", "!=" },
		{ "<=", ">=", "<", ">" }, { "<<", ">>" }, { "+", "-" }, { "*", "/", "%" },
	};
	long a, b;
	int i, skip;
	const char *op;

	if (lvl == 10)
		return power(x);
	a = binary(x, lvl + 1);
	for (;;) {
		for (i = 0; i < 5 && ops[lvl][i]; i++)
			if (eat(x, ops[lvl][i]))
				break;
		if (i == 5 || !ops[lvl][i])
			return a;
		op = ops[lvl][i];
		skip = x->skip;
		if ((lvl == 0 && a) || (lvl == 1 && !a))
			x->skip = 1;
		b = binary(x, lvl + 1);
		x->skip = skip;
		if (!strcmp(op, "||")) a = a || b;
		else if (!strcmp(op, "&&")) a = a && b;
		else if (!strcmp(op, "|")) a |= b;
		else if (!strcmp(op, "^")) a ^= b;
		else if (!strcmp(op, "&")) a &= b;
		else if (!strcmp(op, "==")) a = a == b;
		else if (!strcmp(op, "!=")) a = a != b;
		else if (!strcmp(op, "<=")) a = a <= b;
		else if (!strcmp(op, ">=")) a = a >= b;
		else if (!strcmp(op, "<")) a = a < b;
		else if (!strcmp(op, ">")) a = a > b;
		else if (!strcmp(op, "<<")) a = (long)((unsigned long)a << (b & 63));
		else if (!strcmp(op, ">>")) a >>= b & 63;
		else if (!strcmp(op, "+")) a += b;
		else if (!strcmp(op, "-")) a -= b;
		else if (!strcmp(op, "*")) a *= b;
		else {
			if (!b) {
				if (x->skip) {
					a = 0;
					continue;
				}
				fail(x, "division by 0");
			}
			if (b == -1)
				a = *op == '/' ? (long)(0 - (unsigned long)a) : 0;
			else
				a = *op == '/' ? a / b : a % b;
		}
	}
}

static long ternary(struct ax *x)
{
	long c = binary(x, 0), a, b;
	int skip;
	if (!eat(x, "?"))
		return c;
	skip = x->skip;
	x->skip = skip || !c;
	a = assign_op(x, 1);
	x->skip = skip;
	if (!eat(x, ":"))
		fail(x, "expected `:'");
	x->skip = skip || c;
	b = ternary(x);
	x->skip = skip;
	return c ? a : b;
}

static long assign_op(struct ax *x, int lvl)
{
	static const char *const ops[] = {
		"=", "+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^=", NULL,
	};
	const char *save;
	char *name;
	long v, r;
	int i;

	ws(x);
	save = x->p;
	name = ident(x);
	if (name) {
		x->p += strlen(name);
		ws(x);
		for (i = 0; ops[i]; i++) {
			size_t n = strlen(ops[i]);
			if (!strncmp(x->p, ops[i], n) && x->p[n] != '=')
				break;
		}
		if (ops[i] && !(i == 0 && x->p[1] == '=')) {
			x->p += strlen(ops[i]);
			r = assign_op(x, 1);
			v = i ? var_value(x, name) : 0;
			switch (i) {
			case 0: v = r; break;
			case 1: v += r; break;
			case 2: v -= r; break;
			case 3: v *= r; break;
			case 4:
			case 5:
				if (!r) {
					free(name);
					if (x->skip)
						return 0;
					fail(x, "division by 0");
				}
				if (r == -1)
					v = i == 4 ? (long)(0 - (unsigned long)v) : 0;
				else
					v = i == 4 ? v / r : v % r;
				break;
			case 6: v = (long)((unsigned long)v << (r & 63)); break;
			case 7: v >>= r & 63; break;
			case 8: v &= r; break;
			case 9: v |= r; break;
			default: v ^= r; break;
			}
			store(x, name, v);
			free(name);
			goto comma;
		}
		free(name);
		x->p = save;
	}
	v = ternary(x);
comma:
	if (lvl == 0 && eat(x, ","))
		return assign_op(x, 0);
	return v;
}

int arith_eval(const char *expr, long *out)
{
	struct ax x;
	int base = held.n;
	x.p = expr;
	x.expr = expr;
	x.skip = 0;
	x.depth = 0;
	if (setjmp(x.jb)) {
		while (held.n > base)
			free(held.v[--held.n]);
		return -1;
	}
	ws(&x);
	if (!*x.p) {
		*out = 0;
		return 0;
	}
	*out = assign_op(&x, 0);
	ws(&x);
	if (*x.p)
		fail(&x, "syntax error in expression");
	return 0;
}

int arith_text(const char *raw, long *out)
{
	struct sbuf b = { 0 };
	char *s;
	int r;
	if (*raw == '~') {
		sb_putc(&b, ' ');
		sb_puts(&b, raw);
	}
	s = expand_str(b.s ? b.s : raw);
	free(b.s);
	if (!s)
		return -1;
	r = arith_eval(s, out);
	free(s);
	return r;
}
