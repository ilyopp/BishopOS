#include <regex.h>
#include <stdlib.h>
#include <string.h>

enum { N_CHAR, N_ANY, N_SET, N_BOL, N_EOL, N_GROUP, N_WSTART, N_WEND, N_WB, N_NWB };

struct node {
	int type;
	int min;
	int max;
	unsigned char c;
	unsigned char set[32];
	struct node *next;
	struct node **alts;
	int nalts;
	int cap;
};

struct regex {
	struct node *root;
	int icase;
	int ncap;
};

struct parse {
	const char *p;
	const char *start;
	int ext;
	int icase;
	int err;
	int ncap;
};

struct cont {
	struct node *g;
	int count;
	const char *start;
	struct cont *up;
};

struct ctx {
	const char *begin;
	int icase;
	int flags;
	const char *end;
	const char **cap;
	const char **best;
	int ncap;
};

static int word(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int upper(int c)
{
	return c >= 'a' && c <= 'z' ? c - 32 : c;
}

static struct node *mk(struct parse *p, int type)
{
	struct node *n = calloc(1, sizeof *n);
	if (!n) {
		p->err = 1;
		return NULL;
	}
	n->type = type;
	n->min = n->max = 1;
	return n;
}

static void free_node(struct node *n)
{
	struct node *next;
	int i;
	while (n) {
		next = n->next;
		for (i = 0; i < n->nalts; i++)
			free_node(n->alts[i]);
		free(n->alts);
		free(n);
		n = next;
	}
}

static void set_bit(struct node *n, int c, int icase)
{
	n->set[(unsigned char)c >> 3] |= 1 << (c & 7);
	if (icase) {
		c = lower(c);
		n->set[(unsigned char)c >> 3] |= 1 << (c & 7);
		c = upper(c);
		n->set[(unsigned char)c >> 3] |= 1 << (c & 7);
	}
}

static int in_class(const char *name, size_t len, int c)
{
	static const char *const names[] = {
		"alpha", "digit", "alnum", "upper", "lower", "space",
		"blank", "punct", "print", "graph", "cntrl", "xdigit",
	};
	int i, alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
	int digit = c >= '0' && c <= '9';
	for (i = 0; i < 12; i++)
		if (strlen(names[i]) == len && !strncmp(names[i], name, len))
			break;
	switch (i) {
	case 0: return alpha;
	case 1: return digit;
	case 2: return alpha || digit;
	case 3: return c >= 'A' && c <= 'Z';
	case 4: return c >= 'a' && c <= 'z';
	case 5: return c == ' ' || (c >= '\t' && c <= '\r');
	case 6: return c == ' ' || c == '\t';
	case 7: return c > 32 && c < 127 && !alpha && !digit;
	case 8: return c >= 32 && c < 127;
	case 9: return c > 32 && c < 127;
	case 10: return c < 32 || c == 127;
	case 11: return digit || (lower(c) >= 'a' && lower(c) <= 'f');
	}
	return -1;
}

static struct node *bracket(struct parse *p)
{
	struct node *n = mk(p, N_SET);
	const char *q;
	int neg = 0, first = 1, c, hi, i;

	if (!n)
		return NULL;
	if (*p->p == '^') {
		neg = 1;
		p->p++;
	}
	for (;;) {
		c = (unsigned char)*p->p;
		if (!c) {
			p->err = 1;
			free_node(n);
			return NULL;
		}
		if (c == ']' && !first)
			break;
		first = 0;
		if (c == '[' && p->p[1] == ':') {
			q = strstr(p->p + 2, ":]");
			if (!q || in_class(p->p + 2, q - p->p - 2, 'a') < 0) {
				p->err = 1;
				free_node(n);
				return NULL;
			}
			for (i = 1; i < 256; i++)
				if (in_class(p->p + 2, q - p->p - 2, i))
					set_bit(n, i, p->icase);
			p->p = q + 2;
			continue;
		}
		p->p++;
		if (*p->p == '-' && p->p[1] && p->p[1] != ']') {
			hi = (unsigned char)p->p[1];
			p->p += 2;
			for (i = c; i <= hi; i++)
				set_bit(n, i, p->icase);
		} else {
			set_bit(n, c, p->icase);
		}
	}
	p->p++;
	if (neg) {
		for (i = 0; i < 32; i++)
			n->set[i] = ~n->set[i];
		n->set[0] &= ~1;
	}
	return n;
}

static struct node *escape_set(struct parse *p, int c)
{
	struct node *n = mk(p, N_SET);
	int i, in, neg = c >= 'A' && c <= 'Z';
	if (!n)
		return NULL;
	for (i = 1; i < 256; i++) {
		switch (lower(c)) {
		case 'w': in = in_class("alnum", 5, i) || i == '_'; break;
		case 's': in = in_class("space", 5, i); break;
		default: in = in_class("digit", 5, i); break;
		}
		if (in != neg)
			set_bit(n, i, 0);
	}
	return n;
}

static int is_alt(struct parse *p)
{
	return p->ext ? *p->p == '|' : p->p[0] == '\\' && p->p[1] == '|';
}

static int is_close(struct parse *p)
{
	return p->ext ? *p->p == ')' : p->p[0] == '\\' && p->p[1] == ')';
}

static struct node *alternation(struct parse *p);

static struct node *atom(struct parse *p, int at_start)
{
	struct node *n;
	int c = (unsigned char)*p->p;

	if ((p->ext && c == '(') || (!p->ext && c == '\\' && p->p[1] == '(')) {
		p->p += p->ext ? 1 : 2;
		int c = ++p->ncap;
		n = alternation(p);
		if (!n)
			return NULL;
		n->cap = c;
		if (!is_close(p)) {
			p->err = 1;
			free_node(n);
			return NULL;
		}
		p->p += p->ext ? 1 : 2;
		return n;
	}
	p->p++;
	if (c == '.')
		return mk(p, N_ANY);
	if (c == '[')
		return bracket(p);
	if (c == '^' && (p->ext || at_start))
		return mk(p, N_BOL);
	if (c == '$' && (p->ext || !*p->p || is_alt(p) || is_close(p)))
		return mk(p, N_EOL);
	if (c == '\\' && *p->p) {
		c = (unsigned char)*p->p++;
		if (strchr("wWsSdD", c))
			return escape_set(p, c);
		if (c == '<')
			return mk(p, N_WSTART);
		if (c == '>')
			return mk(p, N_WEND);
		if (c == 'b')
			return mk(p, N_WB);
		if (c == 'B')
			return mk(p, N_NWB);
		if (c == 'n')
			c = '\n';
		else if (c == 't')
			c = '\t';
	}
	n = mk(p, N_CHAR);
	if (n)
		n->c = c;
	return n;
}

static int quantifier(struct parse *p, int *min, int *max)
{
	const char *s = p->p;
	int a = 0, b;
	if (*s == '*') {
		p->p++;
		*min = 0;
		*max = -1;
		return 1;
	}
	if (p->ext ? (*s == '+' || *s == '?') : (s[0] == '\\' && (s[1] == '+' || s[1] == '?'))) {
		if (!p->ext)
			s++;
		*min = *s == '+';
		*max = *s == '+' ? -1 : 1;
		p->p = s + 1;
		return 1;
	}
	if (p->ext ? *s != '{' : !(s[0] == '\\' && s[1] == '{'))
		return 0;
	s += p->ext ? 1 : 2;
	if (*s < '0' || *s > '9')
		return 0;
	while (*s >= '0' && *s <= '9')
		a = a * 10 + *s++ - '0';
	b = a;
	if (*s == ',') {
		s++;
		b = -1;
		if (*s >= '0' && *s <= '9')
			for (b = 0; *s >= '0' && *s <= '9'; s++)
				b = b * 10 + *s - '0';
	}
	if (p->ext ? *s != '}' : !(s[0] == '\\' && s[1] == '}')) {
		p->err = 1;
		return 0;
	}
	p->p = s + (p->ext ? 1 : 2);
	*min = a;
	*max = b;
	return 1;
}

static struct node *sequence(struct parse *p)
{
	struct node *head = NULL, **tail = &head, *n, *g;
	int min, max, start = 1;

	while (*p->p && !is_alt(p) && !is_close(p)) {
		if (start && *p->p == '*') {
			n = mk(p, N_CHAR);
			if (n)
				n->c = *p->p++;
		} else {
			n = atom(p, start);
		}
		start = 0;
		if (!n)
			goto fail;
		while (quantifier(p, &min, &max)) {
			if (n->type == N_BOL || n->type == N_EOL || n->type >= N_WSTART)
				continue;
			if (n->min != 1 || n->max != 1) {
				g = mk(p, N_GROUP);
				if (!g || !(g->alts = malloc(sizeof *g->alts))) {
					free_node(n);
					free(g);
					p->err = 1;
					goto fail;
				}
				g->alts[0] = n;
				g->nalts = 1;
				n = g;
			}
			n->min = min;
			n->max = max;
		}
		if (p->err) {
			free_node(n);
			goto fail;
		}
		*tail = n;
		tail = &n->next;
	}
	return head;
fail:
	free_node(head);
	p->err = 1;
	return NULL;
}

static struct node *alternation(struct parse *p)
{
	struct node *g = mk(p, N_GROUP), *s, **alts;
	if (!g)
		return NULL;
	for (;;) {
		s = sequence(p);
		if (p->err) {
			free_node(g);
			return NULL;
		}
		alts = realloc(g->alts, (g->nalts + 1) * sizeof *alts);
		if (!alts) {
			free_node(s);
			free_node(g);
			p->err = 1;
			return NULL;
		}
		g->alts = alts;
		g->alts[g->nalts++] = s;
		if (!is_alt(p))
			return g;
		p->p += p->ext ? 1 : 2;
	}
}

struct regex *rx_compile(const char *pattern, int flags)
{
	struct parse p = { pattern, pattern, flags & RX_EXTENDED, (flags & RX_ICASE) != 0, 0, 0 };
	struct regex *re;
	struct node *root = alternation(&p);
	if (!root || p.err || *p.p) {
		free_node(root);
		return NULL;
	}
	re = malloc(sizeof *re);
	if (!re) {
		free_node(root);
		return NULL;
	}
	re->root = root;
	re->icase = p.icase;
	re->ncap = p.ncap;
	return re;
}

static int match(struct ctx *x, struct node *n, const char *s, struct cont *k);

static int one(struct ctx *x, struct node *n, const char *s)
{
	unsigned char c = *s;
	if (!c)
		return 0;
	if (n->type == N_ANY)
		return 1;
	if (n->type == N_CHAR)
		return x->icase ? lower(c) == lower(n->c) : c == n->c;
	return (n->set[c >> 3] >> (c & 7)) & 1;
}

static int group(struct ctx *x, struct node *g, const char *s, int count, struct cont *k)
{
	struct cont c;
	int i;
	if (g->max < 0 || count < g->max) {
		c.g = g;
		c.count = count + 1;
		c.start = s;
		c.up = k;
		for (i = 0; i < g->nalts; i++)
			if (match(x, g->alts[i], s, &c))
				return 1;
	}
	return count >= g->min && match(x, g->next, s, k);
}

static int match(struct ctx *x, struct node *n, const char *s, struct cont *k)
{
	int i, count;
	if (!n) {
		if (!k) {
			if ((x->flags & RX_LINE) && *s)
				return 0;
			if ((x->flags & RX_WORD) && word((unsigned char)*s))
				return 0;
			if (!x->end || s > x->end) {
				x->end = s;
				if (x->best)
					memcpy(x->best, x->cap, 2 * (x->ncap + 1) * sizeof *x->cap);
			}
			return !(x->flags & RX_LONGEST);
		}
		if (k->count > k->g->min && s == k->start)
			return 0;
		if (k->g->cap && x->cap) {
			const char **c = x->cap + 2 * k->g->cap, *a = c[0], *b = c[1];
			c[0] = k->start;
			c[1] = s;
			if (group(x, k->g, s, k->count, k->up))
				return 1;
			c[0] = a;
			c[1] = b;
			return 0;
		}
		return group(x, k->g, s, k->count, k->up);
	}
	switch (n->type) {
	case N_BOL:
		return s == x->begin && match(x, n->next, s, k);
	case N_EOL:
		return !*s && match(x, n->next, s, k);
	case N_GROUP:
		return group(x, n, s, 0, k);
	case N_WSTART: case N_WEND: case N_WB: case N_NWB: {
		int before = s > x->begin && word((unsigned char)s[-1]);
		int after = word((unsigned char)*s);
		int ok = n->type == N_WSTART ? !before && after :
			n->type == N_WEND ? before && !after :
			n->type == N_WB ? before != after : before == after;
		return ok && match(x, n->next, s, k);
	}
	}
	for (count = 0; (n->max < 0 || count < n->max) && one(x, n, s + count); count++)
		;
	for (i = count; i >= n->min; i--)
		if (match(x, n->next, s + i, k))
			return 1;
	return 0;
}

int rx_search(const struct regex *re, const char *line, const char *from, int flags, const char **start, const char **end)
{
	struct ctx x = { line, re->icase, flags, NULL, NULL, NULL, 0 };
	const char *t = from;
	for (;;) {
		if (!(flags & RX_WORD) || t == line || !word((unsigned char)t[-1])) {
			x.end = NULL;
			group(&x, re->root, t, 0, NULL);
			if (x.end) {
				if (start)
					*start = t;
				if (end)
					*end = x.end;
				return 1;
			}
		}
		if (!*t || (flags & RX_LINE))
			return 0;
		t++;
	}
}

int rx_exec(const struct regex *re, const char *s)
{
	return rx_search(re, s, s, 0, NULL, NULL);
}

int rx_groups(const struct regex *re)
{
	return re->ncap;
}

int rx_match(const struct regex *re, const char *line, const char *from, const char **sub)
{
	size_t n = 2 * (re->ncap + 1);
	const char **cap = calloc(n, sizeof *cap);
	struct ctx x = { line, re->icase, RX_LONGEST, NULL, cap, sub, re->ncap };
	const char *t = from;
	if (!cap)
		return -1;
	memset(sub, 0, n * sizeof *sub);
	for (;; t++) {
		x.end = NULL;
		memset(cap, 0, n * sizeof *cap);
		group(&x, re->root, t, 0, NULL);
		if (x.end) {
			sub[0] = t;
			sub[1] = x.end;
			free(cap);
			return 1;
		}
		if (!*t)
			break;
	}
	free(cap);
	return 0;
}

void rx_free(struct regex *re)
{
	if (re) {
		free_node(re->root);
		free(re);
	}
}
