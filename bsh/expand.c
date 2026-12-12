#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

#define PATH_LEN 4096

enum { A_LIT, A_EXP, A_Q, A_MARK };
enum { M_FIELDS, M_STR, M_PAT };

struct ex {
	int mode;
	struct sbuf s;
	struct sbuf a;
	struct sbuf *ps;
	struct sbuf *pa;
	int np;
	int pcap;
	int at_seen;
};

int exp_failed;

static char gpath[PATH_LEN];

static void walk(struct ex *x, const char *p, const char *end, int dq);
static const char *skip_group(const char *p, const char *end, char open, char close);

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
	int i;

	if ((*name == '@' || *name == '*') && !name[1]) {
		f = ifs();
		for (i = 0; i < pos_n; i++) {
			if (i && (*name == '@' || *f))
				sb_putc(&b, *name == '@' ? ' ' : *f);
			sb_puts(&b, pos_v[i]);
		}
		return sb_take(&b);
	}
	if (name[0] && !name[1] && strchr("#?$!-", *name)) {
		switch (*name) {
		case '#': snprintf(buf, sizeof buf, "%d", pos_n); break;
		case '?': snprintf(buf, sizeof buf, "%d", status); break;
		case '$': snprintf(buf, sizeof buf, "%d", (int)shell_pid); break;
		case '!':
			if (!last_bg)
				return NULL;
			snprintf(buf, sizeof buf, "%d", (int)last_bg);
			break;
		default:
			snprintf(buf, sizeof buf, "%s%s%s%s%s%s", opt_errexit ? "e" : "", opt_noglob ? "f" : "",
				 interactive ? "i" : "", opt_nounset ? "u" : "", opt_xtrace ? "x" : "", "hB");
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

static char *sub_expand(const char *p, const char *end, int mode)
{
	struct ex y;
	struct sbuf out = { 0 };
	size_t i;
	memset(&y, 0, sizeof y);
	y.mode = mode;
	walk(&y, p, end, 0);
	for (i = 0; i < y.s.len; i++) {
		if (y.a.s[i] == A_MARK)
			continue;
		if (mode == M_PAT && y.a.s[i] == A_Q && strchr("*?[]\\", y.s.s[i]))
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

static char *replace(const char *v, const char *s, const char *end)
{
	struct sbuf b = { 0 };
	const char *q;
	char *pat, *rep;
	int all = 0, anch = 0, done = 0;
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
	rep = q < end ? sub_expand(q + 1, end, M_STR) : xstrdup("");
	fl = pat_fixed(pat);
	if (fl > 0 && !anch) {
		for (i = 0; i < len;) {
			if (!done && i + fl <= len && match_n(pat, v + i, fl)) {
				sb_puts(&b, rep);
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
			sb_puts(&b, rep);
		sb_puts(&b, v + (j >= 0 ? j : 0));
	} else if (anch == 2) {
		for (i = 0; i <= len && !glob_match_n(pat, v + i, len - i); i++)
			;
		sb_put(&b, v, i <= len ? i : len);
		if (i <= len)
			sb_puts(&b, rep);
	} else {
		for (i = 0; i < len;) {
			if (!done && *pat) {
				for (j = len; j > i && !match_n(pat, v + i, j - i); j--)
					;
				if (j > i) {
					sb_puts(&b, rep);
					i = j;
					done = !all;
					continue;
				}
			}
			sb_putc(&b, v[i++]);
		}
	}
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

static const char *sub_end(const char *p);

static char *lookup_ref(const char *name)
{
	return strchr(name, '[') ? ref_get(name) : lookup(name);
}

static void array_brace(struct ex *x, const char *name, int star, int indirect, int len_op,
	const char *op, const char *end, int dq, const char *p)
{
	char **vals, **keys, **res, buf[32];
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
	res = xmalloc((n + 1) * sizeof *res);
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
		free(res);
		goto out;
	case ':':
		for (q = op + 1; q < end && *q != ':'; q++)
			;
		if (arith_part(op + 1, q, &off) < 0) {
			free(res);
			goto out;
		}
		if (off < 0)
			off += n ? idx[n - 1] + 1 : 0;
		if (off < 0) {
			free(res);
			goto out;
		}
		for (i = 0; i < n && idx[i] < off; i++)
			;
		off = i;
		cnt = n - off;
		if (q < end) {
			if (arith_part(q + 1, end, &cnt) < 0) {
				free(res);
				goto out;
			}
			if (cnt < 0) {
				sherr("%ld: substring expression < 0\n", cnt);
				exp_failed = 1;
				free(res);
				goto out;
			}
			if (off + cnt > n)
				cnt = n - off;
		}
		put_list(x, vals + off, cnt, star, dq);
		free(res);
		goto out;
	case '#': case '%': case '/': case '^': case ',':
		for (i = 0; i < n; i++)
			res[i] = *op == '/' ? replace(vals[i], op + 1, end) :
				(*op == '^' || *op == ',') ? convert(vals[i], op) : trim(vals[i], op, end);
		put_list(x, res, n, star, dq);
		for (i = 0; i < n; i++)
			free(res[i]);
		free(res);
		goto out;
	default:
		free(res);
		bad(p, end);
	}
out:
	for (i = 0; i < n; i++)
		free(vals[i]);
	free(vals);
	free(idx);
}

static void brace(struct ex *x, const char *p, const char *end, int dq)
{
	const char *s = p, *op;
	char *name, *val, *word, *r, buf[32];
	int len_op = 0, indirect = 0, n = 0, colon, use;

	if (*s == '#' && s + 1 < end) {
		len_op = 1;
		s++;
	} else if (*s == '!' && s + 1 < end) {
		indirect = 1;
		s++;
	}
	n = name_len(s);
	if (!n && s < end && *s >= '0' && *s <= '9')
		while (s + n < end && s[n] >= '0' && s[n] <= '9')
			n++;
	else if (!n && s < end && strchr("@*#?$!-", *s))
		n = 1;
	if (!n) {
		bad(p, end);
		return;
	}
	name = xstrndup(s, n);
	op = s + n;
	if (op < end && *op == '[' && is_name(name)) {
		const char *e = sub_end(op + 1);
		if (!e || e >= end) {
			bad(p, end);
			free(name);
			return;
		}
		if (e == op + 2 && (op[1] == '@' || op[1] == '*')) {
			array_brace(x, name, op[1] == '*', indirect, len_op, e + 1, end, dq, p);
			free(name);
			return;
		}
		free(name);
		name = xstrndup(s, e + 1 - s);
		op = e + 1;
		if (indirect) {
			bad(p, end);
			free(name);
			return;
		}
	}
	if (indirect) {
		char *dummy_n, *dummy_s;
		val = lookup(name);
		free(name);
		if (val && !is_name(val) && ref_split(val, &dummy_n, &dummy_s) == 0) {
			free(dummy_n);
			free(dummy_s);
		} else if (!val || (!is_name(val) && !(*val >= '0' && *val <= '9'))) {
			if (val)
				bad(p, end);
			free(val);
			return;
		}
		name = val;
	}
	if (len_op) {
		if (op != end) {
			bad(p, end);
			free(name);
			return;
		}
		val = lookup_ref(name);
		if (!val && opt_nounset)
			unbound(name);
		snprintf(buf, sizeof buf, "%d", (*name == '@' || *name == '*') && !name[1] ? pos_n : val ? (int)strlen(val) : 0);
		put_str(x, buf, dq);
		free(val);
		free(name);
		return;
	}
	if (op == end && (*name == '@' || *name == '*') && !name[1]) {
		put_list(x, pos_v, pos_n, *name == '*', dq);
		free(name);
		return;
	}
	val = lookup_ref(name);
	if ((*name == '@' || *name == '*') && !name[1] && !pos_n) {
		free(val);
		val = NULL;
	}
	if (op == end) {
		if (!val && opt_nounset)
			unbound(name);
		put_str(x, val, dq);
		goto done;
	}
	colon = *op == ':' && op + 1 < end && strchr("-=?+", op[1]);
	if (colon)
		op++;
	switch (*op) {
	case '-':
	case '=':
	case '?':
	case '+':
		use = colon ? val && *val : val != NULL;
		if (*op == '+') {
			if (use)
				walk(x, op + 1, end, dq);
			break;
		}
		if (use) {
			put_str(x, val, dq);
			break;
		}
		if (*op == '-') {
			walk(x, op + 1, end, dq);
			break;
		}
		word = sub_expand(op + 1, end, M_STR);
		if (*op == '=') {
			if (!is_name(name) && !strchr(name, '[')) {
				sherr("$%s: cannot assign in this way\n", name);
				exp_failed = 1;
			} else if (ref_set(name, word, 0) < 0) {
				exp_failed = 1;
			}
			put_str(x, word, dq);
		} else {
			sherr("%s: %s\n", name, *word ? word : "parameter null or not set");
			exp_failed = 2;
		}
		free(word);
		break;
	case '#':
	case '%':
		if (!val && opt_nounset) {
			unbound(name);
			break;
		}
		r = trim(val ? val : "", op, end);
		put_str(x, r, dq);
		free(r);
		break;
	case '/':
		if (!val && opt_nounset) {
			unbound(name);
			break;
		}
		r = replace(val ? val : "", op + 1, end);
		put_str(x, r, dq);
		free(r);
		break;
	case ':':
		substring(x, name, val, op + 1, end, dq);
		break;
	case '^':
	case ',':
		r = convert(val ? val : "", op);
		put_str(x, r, dq);
		free(r);
		break;
	default:
		bad(p, end);
	}
done:
	free(val);
	free(name);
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
	if (*s == '<' && s[1] != '<' && s[1] != '(') {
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
	while (q < end && *q != '/')
		q++;
	if (q == p)
		v = var_get("HOME");
	else if (q - p == 1 && *p == '+')
		v = var_get("PWD");
	else if (q - p == 1 && *p == '-')
		v = var_get("OLDPWD");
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
		if (*p == '~' && p == start && !dq) {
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

static int has_meta(const char *p, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++) {
		if (p[i] == '\\')
			i++;
		else if (p[i] == '*' || p[i] == '?' || p[i] == '[')
			return 1;
	}
	return 0;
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
	comp = xstrndup(p, clen);
	d = opendir(plen ? gpath : ".");
	if (!d) {
		free(comp);
		return;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (e->d_name[0] == '.' && comp[0] != '.')
			continue;
		if (!glob_match(comp, e->d_name))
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
		if (a[i] != A_Q && strchr("*?[", s[i]))
			meta = 1;
		if (a[i] == A_Q && strchr("*?[]\\", s[i]))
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

static int expand_one(const char *raw, struct strv *out)
{
	struct ex x;
	int i;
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
	if (!strchr(raw, '{'))
		return expand_one(raw, out);
	brace_expand(raw, &words);
	for (i = 0; i < words.n && r == 0; i++)
		r = expand_one(words.v[i], out);
	strv_free(&words);
	return r;
}

char *expand_str(const char *raw)
{
	return sub_expand(raw, raw + strlen(raw), M_STR);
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

static int bracket(const char **pp, char c)
{
	static const char *const classes[] = {
		"alpha", "digit", "alnum", "upper", "lower", "space", "punct", "xdigit", NULL,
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
	return *p == c;
}

static long pat_fixed(const char *p)
{
	long n = 0;
	const char *q;
	for (; *p; p++, n++) {
		if (*p == '*')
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

int glob_match(const char *p, const char *s)
{
	return glob_match_n(p, s, strlen(s));
}

static int glob_match_n(const char *p, const char *s, size_t n)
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
	const char *p, *start;
	for (p = s; p < end;) {
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\n'))
			p++;
		if (p >= end)
			break;
		start = p;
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
