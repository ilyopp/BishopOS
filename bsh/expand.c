#include <dirent.h>
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

#define PATH_LEN 4096

enum { A_LIT, A_EXP, A_Q, A_MARK };
enum { M_FIELDS, M_STR, M_PAT, M_REP };

#define SPECIAL "*?[]\\()|+@!"

struct ex {
	int mode;
	struct sbuf s;
	struct sbuf a;
	struct sbuf *ps;
	struct sbuf *pa;
	int np;
	int pcap;
	int at_seen;
	int closed;
	int assign;
};

int exp_failed;

static char gpath[PATH_LEN];

static void walk(struct ex *x, const char *p, const char *end, int dq);
static const char *skip_group(const char *p, const char *end, char open, char close);
static int glob_match_f(const char *p, const char *s, size_t n, int nocase, int ext);
static const char *ansi(struct ex *x, const char *p, const char *end);

static void put(struct ex *x, char c, int attr)
{
	sb_putc(&x->s, c);
	sb_putc(&x->a, attr);
}

static void put_str(struct ex *x, const char *v, int dq)
{
	if (v)
		while (*v)
			put(x, *v++, dq ? A_Q : A_EXP);
}

static void mark(struct ex *x)
{
	put(x, 0, A_MARK);
}

static void brk_field(struct ex *x)
{
	if (x->mode != M_FIELDS) {
		put(x, ' ', A_Q);
		return;
	}
	if (x->np == x->pcap) {
		x->pcap = x->pcap ? x->pcap * 2 : 8;
		x->ps = xrealloc(x->ps, x->pcap * sizeof *x->ps);
		x->pa = xrealloc(x->pa, x->pcap * sizeof *x->pa);
	}
	x->ps[x->np] = x->s;
	x->pa[x->np] = x->a;
	x->np++;
	memset(&x->s, 0, sizeof x->s);
	memset(&x->a, 0, sizeof x->a);
}

static const char *clamp(const char *p, const char *end)
{
	return p > end ? end : p;
}

static const char *skip_sq(const char *p, const char *end)
{
	for (p++; p < end && *p != '\''; p++)
		;
	return p;
}

static const char *skip_bq(const char *p, const char *end)
{
	for (p++; p < end && *p != '`'; p++)
		if (*p == '\\' && p + 1 < end)
			p++;
	return clamp(p, end);
}

static const char *skip_dollar(const char *p, const char *end)
{
	if (p + 1 < end && (p[1] == '(' || p[1] == '{'))
		return skip_group(p + 1, end, p[1], p[1] == '(' ? ')' : '}');
	return p;
}

static const char *skip_dq(const char *p, const char *end)
{
	for (p++; p < end && *p != '"'; p++) {
		if (*p == '\\' && p + 1 < end)
			p++;
		else if (*p == '`')
			p = skip_bq(p, end);
		else if (*p == '$')
			p = skip_dollar(p, end);
	}
	return clamp(p, end);
}

static const char *skip_group(const char *p, const char *end, char open, char close)
{
	const char *q;
	int depth = 1;
	if (open == '(' && p + 1 < end && p[1] == '\002') {
		q = memchr(p, '\003', end - p);
		return q && q + 1 < end ? q + 1 : end;
	}
	for (p++; p < end; p++) {
		if (*p == '\\' && p + 1 < end)
			p++;
		else if (*p == '\'')
			p = skip_sq(p, end);
		else if (*p == '"')
			p = skip_dq(p, end);
		else if (*p == '`')
			p = skip_bq(p, end);
		else if (*p == '$')
			p = skip_dollar(p, end);
		else if (*p == open)
			depth++;
		else if (*p == close && --depth == 0)
			return p;
		if (p >= end)
			break;
	}
	return end;
}

static char *lookup(const char *name)
{
	char buf[64];
	struct sbuf b = { 0 };
	const char *f;
	static int depth;
	int i;

	if (*name == '-' && !name[1])
		return option_flags();
	if ((*name == '@' || *name == '*') && !name[1]) {
		f = ifs();
		for (i = 0; i < pos_n; i++) {
			if (i && (*name == '@' || *f))
				sb_putc(&b, *name == '@' ? ' ' : *f);
			sb_puts(&b, pos_v[i]);
		}
		return sb_take(&b);
	}
	if (name[0] && !name[1] && strchr("#?$!", *name)) {
		switch (*name) {
		case '#': snprintf(buf, sizeof buf, "%d", pos_n); break;
		case '?': snprintf(buf, sizeof buf, "%d", status); break;
		case '$': snprintf(buf, sizeof buf, "%d", (int)shell_pid); break;
		default:
			if (!last_bg)
				return NULL;
			snprintf(buf, sizeof buf, "%d", (int)last_bg);
		}
		return xstrdup(buf);
	}
	if (*name >= '0' && *name <= '9') {
		i = atoi(name);
		if (!i)
			return xstrdup(arg0);
		return i <= pos_n ? xstrdup(pos_v[i - 1]) : NULL;
	}
	if (!strcmp(name, "LINENO")) {
		snprintf(buf, sizeof buf, "%d", err_line);
		return xstrdup(buf);
	}
	if ((f = var_ref(name)) && *f && strcmp(f, name) && depth < 8) {
		char *v;
		depth++;
		v = strchr(f, '[') ? ref_get(f) : lookup(f);
		depth--;
		return v;
	}
	f = var_get(name);
	return f ? xstrdup(f) : NULL;
}

static void unbound(const char *name)
{
	sherr("%s: unbound variable\n", name);
	exp_failed = 2;
}

static void bad(const char *p, const char *end)
{
	sherr("${%.*s}: bad substitution\n", (int)(end - p), p);
	if (!exp_failed)
		exp_failed = 1;
}

static void put_list(struct ex *x, char **v, int n, int star, int dq)
{
	const char *f = ifs();
	int i;
	if (dq && star) {
		for (i = 0; i < n; i++) {
			if (i && *f)
				put(x, *f, A_Q);
			put_str(x, v[i], 1);
		}
		return;
	}
	if (dq)
		x->at_seen = 1;
	for (i = 0; i < n; i++) {
		if (i)
			brk_field(x);
		put_str(x, v[i], dq);
		if (dq)
			mark(x);
	}
}

static int assigning;

static char *sub_expand(const char *p, const char *end, int mode)
{
	struct ex y;
	struct sbuf out = { 0 };
	size_t i;
	memset(&y, 0, sizeof y);
	y.mode = mode;
	y.assign = assigning;
	assigning = 0;
	walk(&y, p, end, 0);
	for (i = 0; i < y.s.len; i++) {
		if (y.a.s[i] == A_MARK)
			continue;
		if (y.a.s[i] == A_Q && ((mode == M_PAT && strchr(SPECIAL, y.s.s[i])) ||
		    (mode == M_REP && strchr("&\\", y.s.s[i]))))
			sb_putc(&out, '\\');
		sb_putc(&out, y.s.s[i]);
	}
	free(y.s.s);
	free(y.a.s);
	return sb_take(&out);
}

static int glob_match_n(const char *p, const char *s, size_t n);
static long pat_fixed(const char *p);

#define match_n glob_match_n

static char *trim(const char *v, const char *op, const char *end)
{
	int longest = op + 1 < end && op[1] == op[0];
	char *pat = sub_expand(op + 1 + longest, end, M_PAT), *r = NULL;
	long len = strlen(v), i, fl = pat_fixed(pat);

	if (fl >= 0) {
		if (fl <= len && *op == '#' && match_n(pat, v, fl))
			r = xstrdup(v + fl);
		else if (fl <= len && *op == '%' && match_n(pat, v + len - fl, fl))
			r = xstrndup(v, len - fl);
	} else if (*op == '#') {
		for (i = longest ? len : 0; longest ? i >= 0 : i <= len; i += longest ? -1 : 1)
			if (match_n(pat, v, i)) {
				r = xstrdup(v + i);
				break;
			}
	} else {
		for (i = longest ? 0 : len; longest ? i <= len : i >= 0; i += longest ? 1 : -1)
			if (glob_match_n(pat, v + i, len - i)) {
				r = xstrndup(v, i);
				break;
			}
	}
	free(pat);
	return r ? r : xstrdup(v);
}

static void put_rep(struct sbuf *b, const char *rep, const char *m, size_t n)
{
	for (; *rep; rep++) {
		if (*rep == '\\' && rep[1] && strchr("&\\", rep[1]))
			sb_putc(b, *++rep);
		else if (*rep == '&')
			sb_put(b, m, n);
		else
			sb_putc(b, *rep);
	}
}

static char *replace(const char *v, const char *s, const char *end)
{
	struct sbuf b = { 0 };
	const char *q;
	char *pat, *rep;
	int all = 0, anch = 0, done = 0, amp = shopts[SO_PATSUB];
	long len = strlen(v), i, j, fl;

	if (*s == '/') {
		all = 1;
		s++;
	} else if (*s == '#') {
		anch = 1;
		s++;
	} else if (*s == '%') {
		anch = 2;
		s++;
	}
	for (q = s; q < end && *q != '/'; q++) {
		if (*q == '\\' && q + 1 < end)
			q++;
		else if (*q == '\'')
			q = clamp(skip_sq(q, end), end);
		else if (*q == '"')
			q = skip_dq(q, end);
		else if (*q == '$')
			q = skip_dollar(q, end);
		if (q >= end)
			break;
	}
	pat = sub_expand(s, q, M_PAT);
	rep = q < end ? sub_expand(q + 1, end, amp ? M_REP : M_STR) : xstrdup("");
	if (!strpbrk(rep, "&\\"))
		amp = 0;
#define PUT_REP(at, n) (amp ? put_rep(&b, rep, v + (at), n) : sb_puts(&b, rep))
	fl = pat_fixed(pat);
	if (fl > 0 && !anch) {
		for (i = 0; i < len;) {
			if (!done && i + fl <= len && match_n(pat, v + i, fl)) {
				PUT_REP(i, fl);
				i += fl;
				done = !all;
				continue;
			}
			sb_putc(&b, v[i++]);
		}
	} else if (anch == 1) {
		for (j = len; j >= 0 && !match_n(pat, v, j); j--)
			;
		if (j >= 0)
			PUT_REP(0, j);
		sb_puts(&b, v + (j >= 0 ? j : 0));
	} else if (anch == 2) {
		for (i = 0; i <= len && !glob_match_n(pat, v + i, len - i); i++)
			;
		sb_put(&b, v, i <= len ? i : len);
		if (i <= len)
			PUT_REP(i, len - i);
	} else if (!len) {
		if (*pat && match_n(pat, v, 0))
			PUT_REP(0, 0);
	} else {
		for (i = 0; i < len;) {
			if (!done && *pat) {
				for (j = len; j >= i && !match_n(pat, v + i, j - i); j--)
					;
				if (j >= i) {
					PUT_REP(i, j - i);
					done = !all;
					if (j > i) {
						i = j;
						continue;
					}
				}
			}
			sb_putc(&b, v[i++]);
		}
	}
#undef PUT_REP
	free(pat);
	free(rep);
	return sb_take(&b);
}

static int arith_part(const char *p, const char *end, long *out)
{
	char *s = xstrndup(p, end - p);
	int r = arith_text(s, out);
	free(s);
	if (r < 0 && !exp_failed)
		exp_failed = 1;
	return r;
}

static void substring(struct ex *x, const char *name, const char *val, const char *p, const char *end, int dq)
{
	const char *q = p;
	long off, n, len, stop;
	char **list;
	int i, depth = 0;

	for (; q < end && (*q != ':' || depth); q++) {
		if (*q == '(')
			depth++;
		else if (*q == ')')
			depth--;
	}
	if (arith_part(p, q, &off) < 0)
		return;
	if ((*name == '@' || *name == '*') && !name[1]) {
		list = xmalloc((pos_n + 2) * sizeof *list);
		list[0] = arg0;
		for (i = 0; i < pos_n; i++)
			list[i + 1] = pos_v[i];
		len = pos_n + 1;
		if (off < 0)
			off += len;
		if (off < 0)
			off = len;
	} else {
		list = NULL;
		len = val ? strlen(val) : 0;
		if (off < 0)
			off += len;
		if (off < 0 || off > len)
			off = len;
	}
	stop = len;
	if (q < end) {
		if (arith_part(q + 1, end, &n) < 0) {
			free(list);
			return;
		}
		if (n < 0) {
			stop = len + n;
			if (stop < off) {
				sherr("%ld: substring expression < 0\n", n);
				exp_failed = 1;
				free(list);
				return;
			}
		} else if (off + n < len) {
			stop = off + n;
		}
	}
	if (off > stop)
		off = stop;
	if (list) {
		put_list(x, list + off, stop - off, *name == '*', dq);
		free(list);
		return;
	}
	for (n = off; n < stop; n++)
		put(x, val[n], dq ? A_Q : A_EXP);
}

static char *convert(const char *v, const char *op)
{
	char *r = xstrdup(v), *s;
	int up = *op == '^', all = op[1] == op[0];
	for (s = r; *s; s++) {
		if (up && *s >= 'a' && *s <= 'z')
			*s -= 32;
		else if (!up && *s >= 'A' && *s <= 'Z')
			*s += 32;
		if (!all)
			break;
	}
	return r;
}

static char *ansi_text(const char *v)
{
	struct ex y;
	struct sbuf out = { 0 };
	const char *end = v + strlen(v), *p = v;
	size_t i;
	memset(&y, 0, sizeof y);
	y.mode = M_STR;
	while (p < end) {
		p = ansi(&y, p, end);
		if (y.closed)
			put(&y, '\'', A_Q);
	}
	for (i = 0; i < y.s.len; i++)
		if (y.a.s[i] != A_MARK)
			sb_putc(&out, y.s.s[i]);
	free(y.s.s);
	free(y.a.s);
	return sb_take(&out);
}

static char *transform(const char *name, const char *val, int op)
{
	struct sbuf b = { 0 };
	char base[256], f[12];
	int n = name_len(name);
	switch (op) {
	case 'a':
	case 'A':
		if (!n)
			return xstrdup("");
		snprintf(base, sizeof base, "%.*s", n, name);
		if (op == 'A')
			return var_statement(base, val);
		var_attrs(base, f);
		return xstrdup(f);
	}
	if (!val)
		return NULL;
	switch (op) {
	case 'U': return convert(val, "^^");
	case 'u': return convert(val, "^");
	case 'L': return convert(val, ",,");
	case 'E': return ansi_text(val);
	case 'P':
		prompt_text(val, &b);
		return sb_take(&b);
	}
	return full_quote(val);
}

static int is_transform(const char *op, const char *end)
{
	return end - op == 2 && *op == '@' && strchr("QEPAaUuLKk", op[1]);
}

static void list_op(struct ex *x, const char *name, char **vals, int n, int star, const char *op, const char *end,
	int dq)
{
	char **res = xmalloc((n + 1) * sizeof *res);
	int i;
	for (i = 0; i < n; i++)
		res[i] = *op == '/' ? replace(vals[i], op + 1, end) :
			(*op == '^' || *op == ',') ? convert(vals[i], op) :
			*op == '@' ? transform(name, vals[i], op[1]) : trim(vals[i], op, end);
	put_list(x, res, n, star, dq);
	for (i = 0; i < n; i++)
		free(res[i]);
	free(res);
}

static const char *sub_end(const char *p);

static char *lookup_ref(const char *name)
{
	return strchr(name, '[') ? ref_get(name) : lookup(name);
}

static char **pairs(const char *name, long *n)
{
	char **vals, **keys, **v;
	int i, k = arr_list(name, &vals, &keys);
	v = xmalloc((2 * k + 1) * sizeof *v);
	for (i = 0; i < k; i++) {
		v[2 * i] = keys[i];
		v[2 * i + 1] = vals[i];
	}
	free(vals);
	free(keys);
	*n = 2 * k;
	return v;
}

static void array_brace(struct ex *x, const char *name, int star, int indirect, int len_op,
	const char *op, const char *end, int dq, const char *p)
{
	char **vals, **keys, buf[32], *t;
	long n, i, off, cnt, *idx;
	int colon, use, indexed = arr_kind(name) != 2;
	const char *q;
	if (len_op && !indirect) {
		if (op != end)
			bad(p, end);
		snprintf(buf, sizeof buf, "%d", arr_count(name));
		put_str(x, buf, dq);
		return;
	}
	n = arr_list(name, &vals, &keys);
	idx = xmalloc((n + 1) * sizeof *idx);
	for (i = 0; i < n; i++)
		idx[i] = indexed ? strtol(keys[i], NULL, 10) : i;
	if (indirect) {
		for (i = 0; i < n; i++)
			free(vals[i]);
		free(vals);
		vals = keys;
		keys = NULL;
	} else if (keys) {
		for (i = 0; i < n; i++)
			free(keys[i]);
		free(keys);
	}
	if (len_op) {
		if (op != end)
			bad(p, end);
		snprintf(buf, sizeof buf, "%ld", n);
		put_str(x, buf, dq);
		goto out;
	}
	if (op == end) {
		put_list(x, vals, n, star, dq);
		goto out;
	}
	colon = *op == ':' && op + 1 < end && strchr("-=?+", op[1]);
	if (colon)
		op++;
	switch (*op) {
	case '-': case '=': case '?': case '+':
		use = colon ? n > 1 || (n == 1 && *vals[0]) : n > 0;
		if (*op == '+') {
			if (use)
				walk(x, op + 1, end, dq);
		} else if (use) {
			put_list(x, vals, n, star, dq);
		} else if (*op == '?') {
			char *w = sub_expand(op + 1, end, M_STR);
			sherr("%s: %s\n", name, *w ? w : "parameter null or not set");
			exp_failed = 2;
			free(w);
		} else {
			walk(x, op + 1, end, dq);
		}
		goto out;
	case ':':
		for (q = op + 1; q < end && *q != ':'; q++)
			;
		if (arith_part(op + 1, q, &off) < 0)
			goto out;
		if (off < 0)
			off += n ? idx[n - 1] + 1 : 0;
		if (off < 0)
			goto out;
		for (i = 0; i < n && idx[i] < off; i++)
			;
		off = i;
		cnt = n - off;
		if (q < end) {
			if (arith_part(q + 1, end, &cnt) < 0)
				goto out;
			if (cnt < 0) {
				sherr("%ld: substring expression < 0\n", cnt);
				exp_failed = 1;
				goto out;
			}
			if (off + cnt > n)
				cnt = n - off;
		}
		put_list(x, vals + off, cnt, star, dq);
		goto out;
	case '@':
		if (!is_transform(op, end)) {
			bad(p, end);
			goto out;
		}
		if (op[1] == 'A' || op[1] == 'K') {
			t = op[1] == 'A' ? var_statement(name, NULL) : arr_pairs(name);
			put_str(x, t, dq);
			free(t);
			goto out;
		}
		if (op[1] == 'k') {
			for (i = 0; i < n; i++)
				free(vals[i]);
			free(vals);
			vals = pairs(name, &n);
			put_list(x, vals, n, star, dq);
			goto out;
		}
		list_op(x, name, vals, n, star, op, end, dq);
		goto out;
	case '#': case '%': case '/': case '^': case ',':
		list_op(x, name, vals, n, star, op, end, dq);
		goto out;
	default:
		bad(p, end);
	}
out:
	for (i = 0; i < n; i++)
		free(vals[i]);
	free(vals);
	free(idx);
}

static int is_all(const char *name)
{
	return (*name == '@' || *name == '*') && !name[1];
}

static int parameter_len(const char *s, const char *end)
{
	int n = name_len(s);
	if (n || s >= end)
		return n;
	while (s + n < end && s[n] >= '0' && s[n] <= '9')
		n++;
	return n ? n : strchr("@*#?$!-", *s) != NULL;
}

static char *indirect_name(const char *name, const char *p, const char *end)
{
	char *to = lookup(name), *array, *key;
	if (!to || is_name(to) || (*to >= '0' && *to <= '9'))
		return to;
	if (ref_split(to, &array, &key) == 0) {
		free(array);
		free(key);
		return to;
	}
	bad(p, end);
	free(to);
	return NULL;
}

static void use_default(struct ex *x, const char *name, const char *val, const char *op, const char *end, int use, int dq)
{
	char *word;
	if (*op != '+' && use) {
		put_str(x, val, dq);
		return;
	}
	if (*op == '+' || *op == '-') {
		if (use == (*op == '+'))
			walk(x, op + 1, end, dq);
		return;
	}
	word = sub_expand(op + 1, end, M_STR);
	if (*op == '?') {
		sherr("%s: %s\n", name, *word ? word : "parameter null or not set");
		exp_failed = 2;
	} else {
		if (!is_name(name) && !strchr(name, '[')) {
			sherr("$%s: cannot assign in this way\n", name);
			exp_failed = 1;
		} else if (ref_set(name, word, 0) < 0) {
			exp_failed = 1;
		}
		put_str(x, word, dq);
	}
	free(word);
}

static void put_changed(struct ex *x, const char *name, const char *val, const char *op, const char *p, const char *end, int dq)
{
	const char *from = val ? val : "";
	char *r;
	if (!val && opt_nounset && strchr("#%/", *op)) {
		unbound(name);
		return;
	}
	if (*op == '#' || *op == '%') {
		r = trim(from, op, end);
	} else if (*op == '/') {
		r = replace(from, op + 1, end);
	} else if (*op == '^' || *op == ',') {
		r = convert(from, op);
	} else if (*op == '@' && is_transform(op, end)) {
		r = transform(name, val, op[1]);
	} else {
		bad(p, end);
		return;
	}
	put_str(x, r, dq);
	free(r);
}

static void put_length(struct ex *x, const char *name, int dq)
{
	char *val = lookup_ref(name), buf[32];
	if (!val && opt_nounset)
		unbound(name);
	snprintf(buf, sizeof buf, "%d", is_all(name) ? pos_n : val ? (int)strlen(val) : 0);
	put_str(x, buf, dq);
	free(val);
}

static void put_value(struct ex *x, const char *name, const char *op, const char *p, const char *end, int dq)
{
	char *val;
	int colon;
	if (is_all(name) && op == end) {
		put_list(x, pos_v, pos_n, *name == '*', dq);
		return;
	}
	if (is_all(name) && (strchr("#%/^,", *op) || is_transform(op, end))) {
		list_op(x, "", pos_v, pos_n, *name == '*', op, end, dq);
		return;
	}
	val = lookup_ref(name);
	if (is_all(name) && !pos_n) {
		free(val);
		val = NULL;
	}
	if (op == end) {
		if (!val && opt_nounset)
			unbound(name);
		put_str(x, val, dq);
		free(val);
		return;
	}
	colon = *op == ':' && op + 1 < end && strchr("-=?+", op[1]);
	if (colon)
		op++;
	if (strchr("-=?+", *op))
		use_default(x, name, val, op, end, colon ? val && *val : val != NULL, dq);
	else if (*op == ':')
		substring(x, name, val, op + 1, end, dq);
	else
		put_changed(x, name, val, op, p, end, dq);
	free(val);
}

static void brace(struct ex *x, const char *p, const char *end, int dq)
{
	int len_op = *p == '#' && p + 1 < end, indirect = *p == '!' && p + 1 < end, n;
	const char *s = p + (len_op || indirect), *op, *ref, *close;
	char *name, *to;

	n = parameter_len(s, end);
	if (!n) {
		bad(p, end);
		return;
	}
	name = xstrndup(s, n);
	op = s + n;
	if (indirect && end - op == 1 && (*op == '*' || *op == '@') && is_name(name)) {
		struct strv list = { 0 };
		var_names(name, &list);
		put_list(x, list.v, list.n, *op == '*', dq);
		strv_free(&list);
		goto out;
	}
	if (is_name(name) && (ref = var_ref(name))) {
		if (indirect && op == end) {
			put_str(x, ref, dq);
			goto out;
		}
		if (*ref && strcmp(ref, name)) {
			to = xstrdup(ref);
			free(name);
			name = to;
		}
	}
	if (op < end && *op == '[' && is_name(name)) {
		close = sub_end(op + 1);
		if (!close || close >= end) {
			bad(p, end);
			goto out;
		}
		if (close == op + 2 && (op[1] == '@' || op[1] == '*')) {
			array_brace(x, name, op[1] == '*', indirect, len_op, close + 1, end, dq, p);
			goto out;
		}
		if (indirect) {
			bad(p, end);
			goto out;
		}
		to = xmalloc(n = strlen(name) + (close + 1 - op) + 1);
		snprintf(to, n, "%s%.*s", name, (int)(close + 1 - op), op);
		free(name);
		name = to;
		op = close + 1;
	}
	if (indirect) {
		to = indirect_name(name, p, end);
		free(name);
		name = to;
		if (!name)
			return;
	}
	if (!len_op)
		put_value(x, name, op, p, end, dq);
	else if (op == end)
		put_length(x, name, dq);
	else
		bad(p, end);
out:
	free(name);
}

static int only_word(const char *s)
{
	int quote = 0, depth = 0;
	s += strspn(s, " \t");
	if (!*s || *s == '\n' || *s == '&')
		return 0;
	for (; *s; s++) {
		if (*s == '\\' && quote != '\'' && s[1])
			s++;
		else if (quote) {
			if (*s == quote)
				quote = 0;
		} else if (*s == '\'' || *s == '"')
			quote = *s;
		else if (*s == '$' && (s[1] == '{' || s[1] == '('))
			depth++, s++;
		else if (depth && (*s == '}' || *s == ')'))
			depth--;
		else if (!depth && strchr(" \t\n;|&<>()", *s))
			break;
	}
	return !s[strspn(s, " \t\n")];
}

static void cmdsub(struct ex *x, const char *src, int dq)
{
	struct sbuf out = { 0 };
	size_t i;
	int nul = 0;
	const char *s = src;
	char *file, *text;
	while (*s == ' ' || *s == '\t' || *s == '\n')
		s++;
	if (*s == '<' && s[1] != '<' && s[1] != '(' && only_word(s + 1)) {
		file = expand_str(s + 1 + strspn(s + 1, " \t"));
		file[strcspn(file, "\n")] = 0;
		while (*file && strchr(" \t", file[strlen(file) - 1]))
			file[strlen(file) - 1] = 0;
		if (read_file(file, &text) == 0) {
			sb_puts(&out, text);
			free(text);
			cmdsub_status = 0;
		} else {
			sherr("%s: %s\n", file, strerror(errno));
			cmdsub_status = 1;
		}
		free(file);
	} else {
		run_cmdsub(src, &out);
	}
	while (out.len && out.s[out.len - 1] == '\n')
		out.len--;
	for (i = 0; i < out.len; i++) {
		if (out.s[i])
			put(x, out.s[i], dq ? A_Q : A_EXP);
		else if (!nul++)
			sherr("warning: command substitution: ignored null byte in input\n");
	}
	free(out.s);
}

static void backquote(struct ex *x, const char *p, const char *end, int dq)
{
	struct sbuf src = { 0 };
	char *s;
	for (; p < end; p++) {
		if (*p == '\\' && p + 1 < end && (strchr("$`\\", p[1]) || (dq == 1 && p[1] == '"')))
			p++;
		sb_putc(&src, *p);
	}
	s = sb_take(&src);
	cmdsub(x, s, dq);
	free(s);
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static const char *ansi(struct ex *x, const char *p, const char *end)
{
	int c, i, v;
	while (p < end && *p != '\'') {
		c = (unsigned char)*p++;
		if (c == '\\' && p < end) {
			c = (unsigned char)*p++;
			switch (c) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'a': c = 7; break;
			case 'b': c = 8; break;
			case 'e':
			case 'E': c = 27; break;
			case 'f': c = 12; break;
			case 'v': c = 11; break;
			case 'x':
				for (v = 0, i = 0; i < 2 && p < end && hexval(*p) >= 0; i++)
					v = v * 16 + hexval(*p++);
				c = v;
				break;
			case '\\':
			case '\'':
			case '"':
			case '?':
				break;
			default:
				if (c >= '0' && c <= '7') {
					for (v = c - '0', i = 1; i < 3 && p < end && *p >= '0' && *p <= '7'; i++)
						v = v * 8 + *p++ - '0';
					c = v;
				} else {
					put(x, '\\', A_Q);
				}
			}
		}
		if (c)
			put(x, c, A_Q);
	}
	mark(x);
	x->closed = p < end;
	return p < end ? p + 1 : p;
}

static const char *dollar(struct ex *x, const char *p, const char *end, int dq)
{
	const char *q;
	char *name, *v, buf[32];
	long r;
	int n;

	if (*p == '{') {
		q = skip_group(p, end, '{', '}');
		brace(x, p + 1, q, dq);
		return q < end ? q + 1 : q;
	}
	if (*p == '(' && p[1] == '\002') {
		q = skip_group(p, end, '(', ')');
		name = xstrndup(p + 2, q - p - 3);
		cmdsub(x, name, dq);
		free(name);
		return q < end ? q + 1 : q;
	}
	if (*p == '(') {
		q = skip_group(p, end, '(', ')');
		if (p[1] == '(' && q > p + 2 && q[-1] == ')' && skip_group(p + 1, end, '(', ')') == q - 1) {
			if (arith_part(p + 2, q - 1, &r) == 0) {
				snprintf(buf, sizeof buf, "%ld", r);
				put_str(x, buf, dq);
			}
			return q + 1;
		}
		name = xstrndup(p + 1, q - p - 1);
		cmdsub(x, name, dq);
		free(name);
		return q < end ? q + 1 : q;
	}
	if (*p == '\'' && !dq)
		return ansi(x, p + 1, end);
	if (*p == '"' && !dq)
		return p;
	if (*p == '@' || *p == '*') {
		put_list(x, pos_v, pos_n, *p == '*', dq);
		return p + 1;
	}
	n = strchr("#?$!-0123456789", *p) ? 1 : name_len(p);
	if (!n) {
		put(x, '$', dq ? A_Q : A_LIT);
		return p;
	}
	name = xstrndup(p, n);
	v = lookup(name);
	if (!v && opt_nounset)
		unbound(name);
	put_str(x, v, dq);
	free(v);
	free(name);
	return p + n;
}

static void tilde(struct ex *x, const char **pp, const char *end)
{
	const char *p = *pp + 1, *q = p, *v = NULL;
	while (q < end && *q != '/' && !(x->assign && *q == ':'))
		q++;
	if (q == p)
		v = var_get("HOME");
	else if (q - p == 1 && *p == '+')
		v = var_get("PWD");
	else if (q - p == 1 && *p == '-')
		v = var_get("OLDPWD");
	else if ((*p >= '0' && *p <= '9') || (q - p > 1 && (*p == '+' || *p == '-') && p[1] >= '0' && p[1] <= '9')) {
		char *e;
		long n = strtol(p, &e, 10);
		if (e == q)
			v = dirs_entry(*p == '-' ? dirs_count() - 1 + n : n);
	} else {
		struct passwd *pw;
		char *user = xstrndup(p, q - p);
		pw = is_name(user) || strchr(user, '-') ? getpwnam(user) : NULL;
		free(user);
		v = pw ? pw->pw_dir : NULL;
	}
	if (!v) {
		put(x, '~', A_LIT);
		*pp = p;
		return;
	}
	put_str(x, v, 1);
	mark(x);
	*pp = q;
}

static void walk(struct ex *x, const char *p, const char *end, int dq)
{
	const char *start = p, *q;
	int lit = dq ? A_Q : A_LIT, save;

	while (p < end) {
		if (*p == '~' && (p == start || (x->assign && p[-1] == ':')) && !dq) {
			tilde(x, &p, end);
			continue;
		}
		if (*p == '\\') {
			if (p + 1 >= end) {
				put(x, '\\', lit);
				p++;
			} else if (!dq || strchr(dq == 2 ? "$`\\\n" : "$`\"\\\n", p[1])) {
				if (p[1] != '\n')
					put(x, p[1], A_Q);
				p += 2;
			} else {
				put(x, '\\', A_Q);
				p++;
			}
			continue;
		}
		if (*p == '\'' && !dq) {
			q = skip_sq(p, end);
			for (p++; p < q; p++)
				put(x, *p, A_Q);
			mark(x);
			p = q < end ? q + 1 : q;
			continue;
		}
		if (*p == '"' && !dq) {
			q = skip_dq(p, end);
			save = x->at_seen;
			x->at_seen = 0;
			walk(x, p + 1, q, 1);
			if (!x->at_seen)
				mark(x);
			x->at_seen = save;
			p = q < end ? q + 1 : q;
			continue;
		}
		if (*p == '`') {
			q = skip_bq(p, end);
			backquote(x, p + 1, q, dq);
			p = q < end ? q + 1 : q;
			continue;
		}
		if (*p == '$' && p + 1 < end) {
			p = dollar(x, p + 1, end, dq);
			continue;
		}
		if (!dq && (*p == '<' || *p == '>') && end - p > 2 && p[1] == '(' && p[2] == '\002') {
			char *src, *path;
			q = skip_group(p + 1, end, '(', ')');
			src = xstrndup(p + 3, q - p >= 4 ? q - p - 4 : 0);
			path = run_procsub(src, *p == '<');
			for (save = 0; path[save]; save++)
				put(x, path[save], A_Q);
			mark(x);
			free(path);
			free(src);
			p = q < end ? q + 1 : q;
			continue;
		}
		put(x, *p++, lit);
	}
}

static int ext_open(const char *p)
{
	return p[0] && p[1] == '(' && strchr("?*+@!", p[0]);
}

static int has_meta(const char *p, size_t n)
{
	size_t i;
	if (n && n <= 2 && !strncmp(p, "..", n))
		return 0;
	for (i = 0; i < n; i++) {
		if (p[i] == '\\')
			i++;
		else if (p[i] == '*' || p[i] == '?' || (p[i] == '[' && memchr(p + i, ']', n - i)) || shopts[SO_NOCASEGLOB] ||
			 (shopts[SO_EXTGLOB] && ext_open(p + i)))
			return 1;
	}
	return 0;
}

static int hidden(const char *name)
{
	return name[0] == '.' && (!shopts[SO_DOTGLOB] || !name[1] || (name[1] == '.' && !name[2]));
}

static void glob_walk(size_t plen, const char *p, struct strv *res);

static void star_walk(size_t plen, const char *rest, struct strv *res)
{
	struct dirent *e;
	struct stat st;
	size_t n;
	int dir;
	DIR *d = opendir(plen ? gpath : ".");
	if (!d)
		return;
	while ((e = readdir(d))) {
		n = strlen(e->d_name);
		if (hidden(e->d_name) || plen + n + 2 > sizeof gpath)
			continue;
		memcpy(gpath + plen, e->d_name, n + 1);
		dir = lstat(gpath, &st) == 0 && S_ISDIR(st.st_mode);
		if (!rest)
			strv_push(res, xstrdup(gpath));
		else if (!*rest && !dir && stat(gpath, &st) == 0 && S_ISDIR(st.st_mode)) {
			memcpy(gpath + plen + n, "/", 2);
			strv_push(res, xstrdup(gpath));
		}
		if (!dir)
			continue;
		memcpy(gpath + plen + n, "/", 2);
		if (rest)
			glob_walk(plen + n + 1, rest, res);
		gpath[plen + n + 1] = 0;
		star_walk(plen + n + 1, rest, res);
	}
	closedir(d);
	gpath[plen] = 0;
}

static void glob_walk(size_t plen, const char *p, struct strv *res)
{
	const char *slash = strchr(p, '/');
	size_t clen = slash ? (size_t)(slash - p) : strlen(p), i, nlen;
	char *comp;
	struct dirent *e;
	struct stat st;
	DIR *d;

	if (!has_meta(p, clen)) {
		for (i = 0; i < clen; i++) {
			if (p[i] == '\\' && i + 1 < clen)
				i++;
			if (plen + 2 >= sizeof gpath)
				return;
			gpath[plen++] = p[i];
		}
		if (slash)
			gpath[plen++] = '/';
		gpath[plen] = 0;
		if (slash)
			glob_walk(plen, slash + 1, res);
		else if (lstat(gpath, &st) == 0)
			strv_push(res, xstrdup(gpath));
		return;
	}
	if (shopts[SO_GLOBSTAR] && clen == 2 && p[0] == '*' && p[1] == '*') {
		while (slash && !strncmp(slash + 1, "**", 2) && (slash[3] == '/' || !slash[3]))
			slash = slash[3] ? slash + 3 : NULL;
		if (slash)
			glob_walk(plen, slash + 1, res);
		else if (plen)
			strv_push(res, xstrdup(gpath));
		gpath[plen] = 0;
		star_walk(plen, slash ? slash + 1 : NULL, res);
		return;
	}
	comp = xstrndup(p, clen);
	d = opendir(plen ? gpath : ".");
	if (!d) {
		free(comp);
		return;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (hidden(e->d_name) && comp[0] != '.')
			continue;
		if (!glob_match_f(comp, e->d_name, strlen(e->d_name), shopts[SO_NOCASEGLOB], shopts[SO_EXTGLOB]))
			continue;
		nlen = strlen(e->d_name);
		if (plen + nlen + 2 > sizeof gpath)
			continue;
		memcpy(gpath + plen, e->d_name, nlen + 1);
		if (slash) {
			gpath[plen + nlen] = '/';
			gpath[plen + nlen + 1] = 0;
			glob_walk(plen + nlen + 1, slash + 1, res);
		} else {
			strv_push(res, xstrdup(gpath));
		}
	}
	closedir(d);
	free(comp);
	gpath[plen] = 0;
}

static void piece(const char *s, const char *a, size_t n, struct strv *out)
{
	struct sbuf plain = { 0 }, pat = { 0 };
	struct strv res = { 0 };
	size_t i;
	int meta = 0, j, k;
	char *t;

	for (i = 0; i < n; i++) {
		if (a[i] == A_MARK)
			continue;
		if (a[i] != A_Q && (strchr("*?", s[i]) || (s[i] == '[' && memchr(s + i, ']', n - i)) ||
		    (shopts[SO_EXTGLOB] && i + 1 < n && a[i + 1] != A_Q && ext_open(s + i))))
			meta = 1;
		if (a[i] == A_Q && strchr(SPECIAL, s[i]))
			sb_putc(&pat, '\\');
		sb_putc(&pat, s[i]);
		sb_putc(&plain, s[i]);
	}
	if (meta && !opt_noglob) {
		gpath[0] = 0;
		glob_walk(0, pat.s, &res);
		if (res.n) {
			for (j = 1; j < res.n; j++) {
				t = res.v[j];
				for (k = j; k > 0 && strcmp(res.v[k - 1], t) > 0; k--)
					res.v[k] = res.v[k - 1];
				res.v[k] = t;
			}
			for (j = 0; j < res.n; j++)
				strv_push(out, res.v[j]);
			free(res.v);
			free(pat.s);
			free(plain.s);
			return;
		}
		if (shopts[SO_FAILGLOB]) {
			sherr("no match: %.*s\n", (int)plain.len, plain.s);
			exp_failed = 1;
		}
		if (shopts[SO_FAILGLOB] || shopts[SO_NULLGLOB]) {
			free(pat.s);
			free(plain.s);
			return;
		}
	}
	free(pat.s);
	strv_push(out, sb_take(&plain));
}

static void split(const char *s, const char *a, size_t n, struct strv *out)
{
	const char *f = ifs();
	struct sbuf ps = { 0 }, pa = { 0 };
	size_t i = 0;
	int any = 0, ws;

#define ISIFS(k) (a[k] == A_EXP && s[k] && strchr(f, s[k]))
#define ISWS(k) (ISIFS(k) && strchr(" \t\n", s[k]))
	while (i < n && ISWS(i))
		i++;
	while (i < n) {
		if (ISIFS(i)) {
			ws = ISWS(i) ? 1 : 0;
			if (any || !ws)
				piece(ps.s, pa.s, ps.len, out);
			ps.len = pa.len = 0;
			any = 0;
			i++;
			while (i < n && ISWS(i))
				i++;
			if (ws && i < n && ISIFS(i)) {
				i++;
				while (i < n && ISWS(i))
					i++;
			}
			continue;
		}
		sb_putc(&ps, s[i]);
		sb_putc(&pa, a[i]);
		any = 1;
		i++;
	}
	if (any)
		piece(ps.s, pa.s, ps.len, out);
#undef ISIFS
#undef ISWS
	free(ps.s);
	free(pa.s);
}

static const char *brace_skip(const char *p, const char *end)
{
	if (*p == '\\' && p + 1 < end)
		return p + 1;
	if (*p == '\'')
		return skip_sq(p, end);
	if (*p == '"')
		return skip_dq(p, end);
	if (*p == '`')
		return skip_bq(p, end);
	if (*p == '$')
		return skip_dollar(p, end);
	return p;
}

static int seq_num(const char *s, const char *e, long *v, int *width)
{
	const char *p = s;
	int neg = 0;
	long n = 0;
	if (p < e && (*p == '-' || *p == '+'))
		neg = *p++ == '-';
	if (p >= e)
		return 0;
	*width = (p[0] == '0' && e - p > 1) ? (int)(e - s) : 0;
	for (; p < e; p++) {
		if (*p < '0' || *p > '9' || n > (0x7fffffffffffffffL - (*p - '0')) / 10)
			return 0;
		n = n * 10 + *p - '0';
	}
	*v = neg ? -n : n;
	return 1;
}

static int brace_seq(const char *s, const char *e, struct strv *alts)
{
	const char *d1 = NULL, *d2 = NULL, *p;
	long a, b, step = 1, i;
	int wa = 0, wb = 0, ws = 0, w, chars;
	char buf[64];
	for (p = s; p + 1 < e; p++) {
		if (p[0] == '.' && p[1] == '.') {
			if (!d1)
				d1 = p;
			else if (!d2)
				d2 = p;
			else
				return 0;
			p++;
		}
	}
	if (!d1)
		return 0;
	chars = d1 - s == 1 && (d2 ? d2 : e) - (d1 + 2) == 1 &&
		((s[0] | 32) >= 'a' && (s[0] | 32) <= 'z') && ((d1[2] | 32) >= 'a' && (d1[2] | 32) <= 'z');
	if (chars) {
		a = (unsigned char)s[0];
		b = (unsigned char)d1[2];
	} else if (!seq_num(s, d1, &a, &wa) || !seq_num(d1 + 2, d2 ? d2 : e, &b, &wb)) {
		return 0;
	}
	if (d2 && !seq_num(d2 + 2, e, &step, &ws))
		return 0;
	if (step < 0)
		step = -step;
	if (!step)
		step = 1;
	w = wa > wb ? wa : wb;
	if ((a <= b ? (unsigned long)b - (unsigned long)a : (unsigned long)a - (unsigned long)b) / (unsigned long)step >= 1ul << 24) {
		sherr("brace expansion: failed to allocate memory for %lu elements\n",
		      (a <= b ? (unsigned long)b - (unsigned long)a : (unsigned long)a - (unsigned long)b) / (unsigned long)step + 1);
		return 0;
	}
	for (i = a;; i += a <= b ? step : -step) {
		if (chars && i == '\\')
			snprintf(buf, sizeof buf, "''");
		else if (chars && i == '\'')
			snprintf(buf, sizeof buf, "\\'");
		else if (chars)
			snprintf(buf, sizeof buf, "'%c'", (int)i);
		else if (w)
			snprintf(buf, sizeof buf, "%0*ld", w, i);
		else
			snprintf(buf, sizeof buf, "%ld", i);
		strv_push(alts, xstrdup(buf));
		if (a <= b ? (unsigned long)b - (unsigned long)i < (unsigned long)step
			   : (unsigned long)i - (unsigned long)b < (unsigned long)step)
			break;
	}
	return 1;
}

static void brace_expand(const char *w, struct strv *out)
{
	const char *end = w + strlen(w), *p, *q, *start;
	struct strv alts = { 0 };
	struct sbuf b = { 0 };
	int depth, i, comma;
	for (p = w; p < end; p++) {
		if (*p == '$' && p + 1 < end && p[1] == '{') {
			p = brace_skip(p, end);
			continue;
		}
		if (*p != '{') {
			p = brace_skip(p, end);
			continue;
		}
		depth = 1;
		comma = 0;
		for (q = p + 1; q < end; q++) {
			if (*q == '{')
				depth++;
			else if (*q == '}' && --depth == 0)
				break;
			else if (*q == ',' && depth == 1)
				comma = 1;
			else
				q = brace_skip(q, end);
		}
		if (q >= end)
			continue;
		if (comma) {
			depth = 0;
			for (start = p + 1, q = p + 1;; q++) {
				if (*q == '{')
					depth++;
				else if (*q == '}' && depth)
					depth--;
				else if ((*q == ',' && !depth) || (*q == '}' && !depth)) {
					strv_push(&alts, xstrndup(start, q - start));
					start = q + 1;
					if (*q == '}')
						break;
				} else
					q = brace_skip(q, end);
			}
		} else if (!brace_seq(p + 1, q, &alts)) {
			continue;
		}
		for (i = 0; i < alts.n; i++) {
			b.len = 0;
			sb_put(&b, w, p - w);
			sb_puts(&b, alts.v[i]);
			sb_puts(&b, q + 1);
			sb_putc(&b, 0);
			brace_expand(b.s, out);
		}
		free(b.s);
		strv_free(&alts);
		return;
	}
	strv_push(out, xstrdup(w));
}

static char *simple_value(const char *raw, int *quoted)
{
	char name[128];
	const char *v;
	int q = *raw == '"', b, n;
	raw += q;
	if (*raw++ != '$')
		return NULL;
	b = *raw == '{';
	raw += b;
	n = *raw >= '1' && *raw <= '9' ? 1 : name_len(raw);
	if (!n || n >= (int)sizeof name || strcmp(raw + n, b ? q ? "}\"" : "}" : q ? "\"" : ""))
		return NULL;
	*quoted = q;
	if (n == 1 && *raw <= '9')
		return *raw - '0' <= pos_n ? xstrdup(pos_v[*raw - '1']) : NULL;
	memcpy(name, raw, n);
	name[n] = 0;
	if (!strcmp(name, "LINENO"))
		return NULL;
	v = var_get(name);
	return v ? xstrdup(v) : NULL;
}

static int expand_one(const char *raw, struct strv *out)
{
	struct ex x;
	char *v;
	int i, quoted;
	if (*raw && !strpbrk(raw, "$`'\"\\~*?[(\002")) {
		strv_push(out, xstrdup(raw));
		return exp_failed ? -1 : 0;
	}
	if (*raw == '$' || *raw == '"') {
		v = simple_value(raw, &quoted);
		if (v && (quoted || (*v && !strpbrk(v, "*?[(\\") && !strpbrk(v, ifs())))) {
			strv_push(out, v);
			return exp_failed ? -1 : 0;
		}
		free(v);
	}
	memset(&x, 0, sizeof x);
	x.mode = M_FIELDS;
	walk(&x, raw, raw + strlen(raw), 0);
	brk_field(&x);
	for (i = 0; i < x.np; i++) {
		if (x.ps[i].len)
			split(x.ps[i].s, x.pa[i].s, x.ps[i].len, out);
		free(x.ps[i].s);
		free(x.pa[i].s);
	}
	free(x.ps);
	free(x.pa);
	return exp_failed ? -1 : 0;
}

int expand_fields(const char *raw, struct strv *out)
{
	struct strv words = { 0 };
	int i, r = 0;
	if (!opt_brace || !strchr(raw, '{'))
		return expand_one(raw, out);
	brace_expand(raw, &words);
	for (i = 0; i < words.n && r == 0; i++)
		r = expand_one(words.v[i], out);
	strv_free(&words);
	return r;
}

char *expand_str(const char *raw)
{
	char *v;
	int quoted;
	if (!strpbrk(raw, "$`'\"\\~\002"))
		return xstrdup(raw);
	if ((*raw == '$' || *raw == '"') && (v = simple_value(raw, &quoted)))
		return v;
	return sub_expand(raw, raw + strlen(raw), M_STR);
}

char *expand_assign(const char *raw)
{
	assigning = strchr(raw, '~') != NULL;
	return expand_str(raw);
}

char *expand_pattern(const char *raw)
{
	return sub_expand(raw, raw + strlen(raw), M_PAT);
}

char *expand_heredoc(const char *body)
{
	struct ex x;
	struct sbuf out = { 0 };
	size_t i;
	memset(&x, 0, sizeof x);
	x.mode = M_STR;
	walk(&x, body, body + strlen(body), 2);
	for (i = 0; i < x.s.len; i++)
		if (x.a.s[i] != A_MARK)
			sb_putc(&out, x.s.s[i]);
	free(x.s.s);
	free(x.a.s);
	return sb_take(&out);
}

static int fold;

static int bracket1(const char **pp, char c);

static int bracket(const char **pp, char c)
{
	const char *q = *pp, *o = *pp;
	int r = bracket1(&q, c), neg = o[1] == '!' || o[1] == '^';
	if (r >= 0 && fold && r == neg && ((c | 32) >= 'a' && (c | 32) <= 'z')) {
		q = o;
		r = bracket1(&q, c ^ 32);
	}
	*pp = q;
	return r;
}

static int bracket1(const char **pp, char c)
{
	static const char *const classes[] = {
		"alpha", "digit", "alnum", "upper", "lower", "space", "punct", "xdigit",
		"blank", "cntrl", "graph", "print", "word", NULL,
	};
	const char *q = *pp + 1, *start, *e;
	int neg = 0, ok = 0, i, in;
	char lo, hi;

	if (*q == '!' || *q == '^') {
		neg = 1;
		q++;
	}
	start = q;
	while (*q && (*q != ']' || q == start)) {
		if (q[0] == '[' && q[1] == ':' && (e = strstr(q + 2, ":]"))) {
			for (i = 0; classes[i]; i++)
				if ((size_t)(e - q - 2) == strlen(classes[i]) && !strncmp(q + 2, classes[i], e - q - 2))
					break;
			in = 0;
			switch (i) {
			case 0: in = (c | 32) >= 'a' && (c | 32) <= 'z'; break;
			case 1: in = c >= '0' && c <= '9'; break;
			case 2: in = ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9'); break;
			case 3: in = c >= 'A' && c <= 'Z'; break;
			case 4: in = c >= 'a' && c <= 'z'; break;
			case 5: in = c == ' ' || (c >= '\t' && c <= '\r'); break;
			case 6: in = c > 32 && c < 127 && !(((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9')); break;
			case 7: in = (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'); break;
			case 8: in = c == ' ' || c == '\t'; break;
			case 9: in = (c >= 0 && c < 32) || c == 127; break;
			case 10: in = c > 32 && c < 127; break;
			case 11: in = c >= 32 && c < 127; break;
			case 12: in = ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9') || c == '_'; break;
			}
			if (in)
				ok = 1;
			q = e + 2;
			continue;
		}
		lo = *q;
		if (lo == '\\' && q[1])
			lo = *++q;
		hi = lo;
		if (q[1] == '-' && q[2] && q[2] != ']') {
			hi = q[2];
			q += 2;
			if (hi == '\\' && q[1])
				hi = *++q;
		}
		if (c >= lo && c <= hi)
			ok = 1;
		q++;
	}
	if (*q != ']')
		return -1;
	*pp = q;
	return ok != neg;
}

static int one(const char **pp, char c)
{
	const char *p = *pp;
	int r;
	if (!*p)
		return 0;
	if (*p == '?')
		return 1;
	if (*p == '[') {
		r = bracket(pp, c);
		return r >= 0 ? r : c == '[';
	}
	if (*p == '\\' && p[1])
		*pp = ++p;
	return *p == c || (fold && (*p ^ c) == 32 && (c | 32) >= 'a' && (c | 32) <= 'z');
}

static long pat_fixed(const char *p)
{
	long n = 0;
	const char *q;
	for (; *p; p++, n++) {
		if (*p == '*' || (shopts[SO_EXTGLOB] && ext_open(p)))
			return -1;
		if (*p == '[') {
			q = p;
			if (bracket(&q, 'a') >= 0)
				p = q;
		} else if (*p == '\\' && p[1]) {
			p++;
		}
	}
	return n;
}

static const char *group_end(const char *p, const char *pe)
{
	const char *q;
	int depth = 0;
	for (; p < pe; p++) {
		if (*p == '\\' && p + 1 < pe) {
			p++;
		} else if (*p == '[') {
			q = p;
			if (bracket(&q, 'a') >= 0 && q < pe)
				p = q;
		} else if (*p == '(') {
			depth++;
		} else if (*p == ')' && --depth == 0) {
			return p;
		}
	}
	return NULL;
}

static int ext_match(const char *p, const char *pe, const char *s, const char *se);

static const char *group_at(const char *p, const char *pe)
{
	return p + 1 < pe && ext_open(p) ? group_end(p + 1, pe) : NULL;
}

static long alt_len(const char *p, const char *pe)
{
	const char *b;
	long n = 0, len = -1;
	for (;; p++) {
		if (p >= pe || *p == '|') {
			if (len >= 0 && n != len)
				return -1;
			len = n;
			n = 0;
			if (p >= pe)
				return len;
			continue;
		}
		if (*p == '*' || ext_open(p))
			return -1;
		if (*p == '\\' && p + 1 < pe) {
			p++;
		} else if (*p == '[') {
			b = p;
			if (bracket(&b, 'a') >= 0 && b < pe)
				p = b;
		}
		n++;
	}
}

static int any_alt(const char *p, const char *pe, const char *s, const char *se)
{
	const char *q = p, *b;
	int depth = 0;
	for (;; q++) {
		if (q < pe && *q == '\\' && q + 1 < pe) {
			q++;
			continue;
		}
		if (q < pe && *q == '[') {
			b = q;
			if (bracket(&b, 'a') >= 0 && b < pe)
				q = b;
			continue;
		}
		if (q >= pe || (*q == '|' && !depth)) {
			if (ext_match(p, q, s, se))
				return 1;
			if (q >= pe)
				return 0;
			p = q + 1;
		} else if (*q == '(') {
			depth++;
		} else if (*q == ')') {
			depth--;
		}
	}
}

static int ext_group(int op, const char *p, const char *pe, const char *rest, const char *re, const char *s,
	const char *se)
{
	const char *t;
	long len = op == '!' ? -1 : alt_len(p, pe);
	if (len > 0) {
		if ((op == '*' || op == '?') && ext_match(rest, re, s, se))
			return 1;
		while (se - s >= len && any_alt(p, pe, s, s + len)) {
			s += len;
			if (ext_match(rest, re, s, se))
				return 1;
			if (op == '@' || op == '?')
				break;
		}
		return 0;
	}
	if ((op == '*' || op == '?') && ext_match(rest, re, s, se))
		return 1;
	for (t = op == '*' ? s + 1 : s; t <= se; t++) {
		if (any_alt(p, pe, s, t) == (op == '!'))
			continue;
		if ((op == '*' || (op == '+' && t > s)) ? ext_group('*', p, pe, rest, re, t, se) :
		    ext_match(rest, re, t, se))
			return 1;
	}
	return 0;
}

static int ext_match(const char *p, const char *pe, const char *s, const char *se)
{
	const char *e;
	while (p < pe) {
		if ((e = group_at(p, pe)))
			return ext_group(*p, p + 2, e, e + 1, pe, s, se);
		if (*p == '*') {
			while (p < pe && *p == '*' && !group_at(p, pe))
				p++;
			if (p == pe)
				return 1;
			for (; s <= se; s++)
				if (ext_match(p, pe, s, se))
					return 1;
			return 0;
		}
		if (s >= se || !one(&p, *s))
			return 0;
		p++;
		s++;
	}
	return s == se;
}

static int has_group(const char *p)
{
	for (; *p; p++) {
		if (*p == '\\' && p[1])
			p++;
		else if (ext_open(p))
			return 1;
	}
	return 0;
}

static int plain_match(const char *p, const char *s, size_t n);

static int glob_match_f(const char *p, const char *s, size_t n, int nocase, int ext)
{
	int r, old = fold;
	fold = nocase;
	r = ext && has_group(p) ? ext_match(p, p + strlen(p), s, s + n) : plain_match(p, s, n);
	fold = old;
	return r;
}

static int glob_match_n(const char *p, const char *s, size_t n)
{
	return glob_match_f(p, s, n, shopts[SO_NOCASEMATCH], shopts[SO_EXTGLOB]);
}

int glob_match(const char *p, const char *s)
{
	return glob_match_n(p, s, strlen(s));
}

int cond_match(const char *p, const char *s)
{
	return glob_match_f(p, s, strlen(s), shopts[SO_NOCASEMATCH], 1);
}

static int plain_match(const char *p, const char *s, size_t n)
{
	const char *star = NULL, *resume = NULL, *e = s + n;
	while (s < e) {
		if (*p == '*') {
			while (*p == '*')
				p++;
			star = p;
			resume = s;
		} else if (one(&p, *s)) {
			p++;
			s++;
		} else if (star) {
			p = star;
			s = ++resume;
		} else {
			return 0;
		}
	}
	while (*p == '*')
		p++;
	return !*p;
}

static const char *sub_end(const char *p)
{
	int depth = 0;
	for (; *p; p++) {
		if (*p == '[')
			depth++;
		else if (*p == ']' && depth-- == 0)
			return p;
		else if (*p == '\\' && p[1])
			p++;
	}
	return NULL;
}

int ref_split(const char *ref, char **name, char **sub)
{
	int n = name_len(ref);
	const char *e;
	*sub = NULL;
	if (!n)
		return -1;
	*name = xstrndup(ref, n);
	if (!ref[n])
		return 0;
	if (ref[n] != '[' || !(e = sub_end(ref + n + 1)) || e[1]) {
		free(*name);
		return -1;
	}
	*sub = xstrndup(ref + n + 1, e - ref - n - 1);
	return 0;
}

int subscript(const char *name, const char *sub, long *idx, char **key)
{
	long max;
	*key = NULL;
	*idx = 0;
	if (arr_kind(name) == 2) {
		*key = expand_str(sub);
		if (!**key) {
			sherr("%s: bad array subscript\n", name);
			if (!exp_failed)
				exp_failed = 1;
			free(*key);
			*key = NULL;
			return -1;
		}
		return exp_failed ? -1 : 0;
	}
	if (arith_text(sub, idx) < 0) {
		if (!exp_failed)
			exp_failed = 1;
		return -1;
	}
	if (*idx < 0) {
		max = arr_max(name);
		*idx += max + 1;
		if (*idx < 0) {
			sherr("%s[%s]: bad array subscript\n", name, sub);
			if (!exp_failed)
				exp_failed = 1;
			return -1;
		}
	}
	return 0;
}

const char *ref_peek(const char *ref)
{
	char *name, *sub, *key;
	const char *v = NULL;
	long idx;
	if (ref_split(ref, &name, &sub) < 0)
		return NULL;
	if (!sub) {
		v = var_get(name);
	} else if (subscript(name, sub, &idx, &key) == 0) {
		v = arr_get(name, idx, key);
		free(key);
	}
	free(name);
	free(sub);
	return v;
}

char *ref_get(const char *ref)
{
	char *name, *sub, *key;
	const char *v;
	long idx;
	if (ref_split(ref, &name, &sub) < 0)
		return NULL;
	if (!sub) {
		v = var_get(name);
		free(name);
		return v ? xstrdup(v) : NULL;
	}
	if (subscript(name, sub, &idx, &key) < 0) {
		free(name);
		free(sub);
		return NULL;
	}
	v = arr_get(name, idx, key);
	free(name);
	free(sub);
	free(key);
	return v ? xstrdup(v) : NULL;
}

int ref_set(const char *ref, const char *val, int append)
{
	char *name, *sub, *key, *j;
	const char *old;
	long idx;
	int r;
	if (ref_split(ref, &name, &sub) < 0) {
		sherr("`%s': not a valid identifier\n", ref);
		return -1;
	}
	if (!sub) {
		int ex, ro, in;
		if (append && var_append(name, val)) {
			free(name);
			return 0;
		}
		if (append && var_flags(name, &ex, &ro, &in) >= 0 && in && (old = var_get(name))) {
			long a = 0, b = 0;
			char buf[64];
			arith_eval(old, &a);
			if (arith_eval(val, &b) < 0) {
				free(name);
				return -1;
			}
			snprintf(buf, sizeof buf, "%ld", a + b);
			r = var_set(name, buf, 0);
		} else if (append && (old = var_get(name))) {
			j = xmalloc(strlen(old) + strlen(val) + 1);
			strcpy(j, old);
			strcat(j, val);
			r = var_set(name, j, 0);
			free(j);
		} else {
			r = var_set(name, val, 0);
		}
		free(name);
		return r;
	}
	if (!strcmp(sub, "@") || !strcmp(sub, "*")) {
		sherr("%s[%s]: bad array subscript\n", name, sub);
		r = -1;
	} else if (subscript(name, sub, &idx, &key) < 0) {
		r = -1;
	} else {
		r = arr_set(name, idx, key, val, append);
		free(key);
	}
	free(name);
	free(sub);
	return r;
}

int ref_unset(const char *ref)
{
	char *name, *sub, *key;
	long idx;
	int r = 0;
	if (ref_split(ref, &name, &sub) < 0) {
		sherr("`%s': not a valid identifier\n", ref);
		return -1;
	}
	if (!sub) {
		r = var_unset(name);
	} else if (!strcmp(sub, "@") || !strcmp(sub, "*")) {
		r = var_unset(name);
	} else if (subscript(name, sub, &idx, &key) < 0) {
		r = -1;
	} else {
		r = arr_unset(name, idx, key);
		free(key);
	}
	free(name);
	free(sub);
	return r;
}

static void split_raw(const char *s, const char *end, struct strv *out)
{
	const char *p, *start, *e;
	for (p = s; p < end;) {
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\n'))
			p++;
		if (p >= end)
			break;
		start = p;
		if (*p == '[' && (e = sub_end(p + 1)) && e < end && (e[1] == '=' || (e[1] == '+' && e[2] == '=')))
			p = e + 1;
		while (p < end && *p != ' ' && *p != '\t' && *p != '\n') {
			p = brace_skip(p, end);
			p++;
		}
		if (p > end)
			p = end;
		strv_push(out, xstrndup(start, p - start));
	}
}

struct aitem {
	char *keyraw;
	char *val;
	int app;
};

void expand_words(const char *text, struct strv *out)
{
	const char *sep = ifs(), *p = text, *s, *end = text + strlen(text);
	int keep = opt_noglob;
	char *w;
	opt_noglob = 1;
	for (;;) {
		while (*p && strchr(sep, *p))
			p++;
		if (!*p)
			break;
		for (s = p; p < end && !strchr(sep, *p); p++)
			p = brace_skip(p, end);
		if (p > end)
			p = end;
		w = xstrndup(s, p - s);
		expand_fields(w, out);
		free(w);
	}
	opt_noglob = keep;
}

int expand_array_list(const char *name, const char *raw, int append)
{
	struct strv items = { 0 }, fields = { 0 };
	struct aitem *list = NULL;
	const char *end = raw + strlen(raw) - 1, *e;
	char *key, *pkey = NULL;
	long next = 0, idx;
	int i, j, n = 0, cap = 0, kind = arr_kind(name) == 2 ? 2 : 1, r = 0;
	split_raw(raw + 1, end, &items);
	for (i = 0; i < items.n && !r; i++) {
		const char *it = items.v[i];
		if (*it == '[' && (e = sub_end(it + 1)) && (e[1] == '=' || (e[1] == '+' && e[2] == '='))) {
			if (n == cap)
				list = xrealloc(list, (cap = cap ? cap * 2 : 16) * sizeof *list);
			list[n].keyraw = xstrndup(it + 1, e - it - 1);
			list[n].app = e[1] == '+';
			list[n].val = expand_str(e + 2 + list[n].app);
			n++;
		} else {
			expand_fields(it, &fields);
			for (j = 0; j < fields.n; j++) {
				if (n == cap)
					list = xrealloc(list, (cap = cap ? cap * 2 : 16) * sizeof *list);
				list[n].keyraw = NULL;
				list[n].app = 0;
				list[n].val = fields.v[j];
				n++;
			}
			free(fields.v);
			memset(&fields, 0, sizeof fields);
		}
		if (exp_failed)
			r = -1;
	}
	strv_free(&items);
	if (!r) {
		if (!append)
			r = arr_clear(name, kind);
		else if (arr_kind(name) <= 0)
			r = arr_make(name, kind);
	}
	if (!r && append)
		next = arr_max(name) + 1;
	for (i = 0; i < n && !r; i++) {
		if (list[i].keyraw) {
			if (subscript(name, list[i].keyraw, &idx, &key) < 0) {
				r = -1;
			} else {
				r = arr_set(name, idx, key, list[i].val, list[i].app);
				next = idx + 1;
				free(key);
			}
		} else if (kind == 2) {
			if (!pkey) {
				pkey = xstrdup(list[i].val);
				continue;
			}
			r = arr_set(name, 0, pkey, list[i].val, 0);
			free(pkey);
			pkey = NULL;
		} else {
			r = arr_set(name, next++, NULL, list[i].val, 0);
		}
	}
	if (pkey) {
		if (!r)
			r = arr_set(name, 0, pkey, "", 0);
		free(pkey);
	}
	for (i = 0; i < n; i++) {
		free(list[i].keyraw);
		free(list[i].val);
	}
	free(list);
	return r;
}
