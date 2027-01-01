#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define O_NUM   1
#define O_FOLD  2
#define O_REV   4
#define O_BLANK 8
#define O_DICT  16
#define O_HUMAN 32
#define O_NOPR  64
#define O_BEND  128

struct key {
	int sf, sc, ef, ec, opts;
};

struct line {
	char *s;
	size_t len;
};

static struct key *keys;
static int nkeys, gopts, stable, unique, tab = -1, delim = '\n';

static int blank(int c)
{
	return c == ' ' || c == '\t';
}

static const char *field_start(const char *s, const char *e, int f)
{
	while (--f > 0 && s < e) {
		if (tab >= 0) {
			while (s < e && *s != tab)
				s++;
			if (s < e)
				s++;
		} else {
			while (s < e && blank(*s))
				s++;
			while (s < e && !blank(*s))
				s++;
		}
	}
	return s;
}

static const char *field_end(const char *s, const char *e)
{
	if (tab >= 0) {
		while (s < e && *s != tab)
			s++;
	} else {
		while (s < e && blank(*s))
			s++;
		while (s < e && !blank(*s))
			s++;
	}
	return s;
}

static void limits(struct key *k, const struct line *l, const char **ks, const char **ke)
{
	const char *s = l->s, *e = l->s + l->len, *p, *q;
	int i;
	p = field_start(s, e, k->sf);
	if (k->opts & O_BLANK)
		while (p < e && blank(*p))
			p++;
	for (i = 1; i < k->sc && p < e; i++)
		p++;
	if (k->ef <= 0) {
		q = e;
	} else {
		q = field_start(s, e, k->ef);
		if (k->ec <= 0) {
			q = field_end(q, e);
		} else {
			if (k->opts & O_BEND)
				while (q < e && blank(*q))
					q++;
			for (i = 0; i < k->ec && q < e; i++)
				q++;
		}
	}
	if (q < p)
		q = p;
	*ks = p;
	*ke = q;
}

static int num_cmp(const char *a, const char *ae, const char *b, const char *be, int human)
{
	const char *ai, *bi, *af, *bf;
	int an = 0, bn = 0, as = 0, bs = 0, r = 0, la, lb;
	static const char units[] = "KMGTPEZY";
	while (a < ae && blank(*a))
		a++;
	while (b < be && blank(*b))
		b++;
	if (a < ae && *a == '-')
		an = 1, a++;
	if (b < be && *b == '-')
		bn = 1, b++;
	while (a < ae && *a == '0')
		a++;
	while (b < be && *b == '0')
		b++;
	for (ai = a; a < ae && *a >= '0' && *a <= '9'; a++)
		;
	for (bi = b; b < be && *b >= '0' && *b <= '9'; b++)
		;
	la = a - ai;
	lb = b - bi;
	af = a < ae && *a == '.' ? ++a : a;
	while (a < ae && *a >= '0' && *a <= '9')
		a++;
	bf = b < be && *b == '.' ? ++b : b;
	while (b < be && *b >= '0' && *b <= '9')
		b++;
	if (human) {
		const char *u;
		if (a < ae && *a && (u = strchr(units, *a == 'k' ? 'K' : *a)))
			as = u - units + 1;
		if (b < be && *b && (u = strchr(units, *b == 'k' ? 'K' : *b)))
			bs = u - units + 1;
	}
	{
		int az = !la, bz = !lb;
		const char *p;
		for (p = af; az && p < a && *p >= '0' && *p <= '9'; p++)
			if (*p != '0')
				az = 0;
		for (p = bf; bz && p < b && *p >= '0' && *p <= '9'; p++)
			if (*p != '0')
				bz = 0;
		if (az)
			an = 0, as = 0;
		if (bz)
			bn = 0, bs = 0;
		if (an != bn)
			return an ? -1 : 1;
		if (as != bs)
			r = as < bs ? -1 : 1;
		else if (la != lb)
			r = la < lb ? -1 : 1;
		else if ((r = memcmp(ai, bi, la)) == 0) {
			const char *x = af, *y = bf;
			while (!r && ((x < ae && *x >= '0' && *x <= '9') || (y < be && *y >= '0' && *y <= '9'))) {
				int cx = x < ae && *x >= '0' && *x <= '9' ? *x++ : '0';
				int cy = y < be && *y >= '0' && *y <= '9' ? *y++ : '0';
				r = cx - cy;
			}
		}
		if (r > 0)
			r = 1;
		else if (r < 0)
			r = -1;
		return an ? -r : r;
	}
}

static int skip(int c, int opts)
{
	if ((opts & O_DICT) && !blank(c) && !((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z')))
		return 1;
	if ((opts & O_NOPR) && (c < 0x20 || c >= 0x7f))
		return 1;
	return 0;
}

static int text_cmp(const char *a, const char *ae, const char *b, const char *be, int opts)
{
	int ca, cb;
	size_t la, lb;
	int r;
	if (!(opts & (O_FOLD | O_DICT | O_NOPR))) {
		la = ae - a;
		lb = be - b;
		r = memcmp(a, b, la < lb ? la : lb);
		return r ? r : la < lb ? -1 : la > lb;
	}
	for (;;) {
		while (a < ae && skip((unsigned char)*a, opts))
			a++;
		while (b < be && skip((unsigned char)*b, opts))
			b++;
		if (a >= ae || b >= be)
			return (a < ae) - (b < be);
		ca = (unsigned char)*a++;
		cb = (unsigned char)*b++;
		if (opts & O_FOLD) {
			if (ca >= 'a' && ca <= 'z')
				ca -= 32;
			if (cb >= 'a' && cb <= 'z')
				cb -= 32;
		}
		if (ca != cb)
			return ca - cb;
	}
}

static int key_cmp(const struct line *x, const struct line *y)
{
	const char *as, *ae, *bs, *be;
	int i, r, opts;
	for (i = 0; i < nkeys; i++) {
		opts = keys[i].opts;
		limits(&keys[i], x, &as, &ae);
		limits(&keys[i], y, &bs, &be);
		if (opts & (O_NUM | O_HUMAN))
			r = num_cmp(as, ae, bs, be, opts & O_HUMAN);
		else
			r = text_cmp(as, ae, bs, be, opts);
		if (r)
			return opts & O_REV ? -r : r;
	}
	return 0;
}

static int cmp(const void *pa, const void *pb)
{
	const struct line *x = pa, *y = pb;
	int r = key_cmp(x, y);
	if (r || stable || unique)
		return r;
	r = text_cmp(x->s, x->s + x->len, y->s, y->s + y->len, 0);
	return gopts & O_REV ? -r : r;
}

static int parse_opts(const char **p, int *opts)
{
	for (; **p && strchr("bdfhinrM", **p); (*p)++) {
		switch (**p) {
		case 'b': *opts |= O_BLANK; break;
		case 'd': *opts |= O_DICT; break;
		case 'f': *opts |= O_FOLD; break;
		case 'h': *opts |= O_HUMAN; break;
		case 'i': *opts |= O_NOPR; break;
		case 'n': *opts |= O_NUM; break;
		case 'r': *opts |= O_REV; break;
		}
	}
	return 0;
}

static int add_key(const char *spec)
{
	struct key k = { 0, 1, 0, 0, 0 };
	const char *p = spec;
	char *end;
	int o = 0;
	k.sf = strtol(p, &end, 10);
	if (end != p && k.sf == 0) {
		dprintf(2, "sort: field number is zero: invalid field specification '%s'\n", spec);
		exit(2);
	}
	if (end == p || k.sf < 1)
		return -1;
	p = end;
	if (*p == '.') {
		k.sc = strtol(p + 1, &end, 10);
		if (end == p + 1 || k.sc < 1)
			return -1;
		p = end;
	}
	parse_opts(&p, &k.opts);
	if (*p == ',') {
		p++;
		k.ef = strtol(p, &end, 10);
		if (end == p || k.ef < 1)
			return -1;
		p = end;
		if (*p == '.') {
			k.ec = strtol(p + 1, &end, 10);
			if (end == p + 1)
				return -1;
			p = end;
		}
		parse_opts(&p, &o);
		if (o & O_BLANK)
			o = (o & ~O_BLANK) | O_BEND;
		k.opts |= o;
	}
	if (*p)
		return -1;
	keys = realloc(keys, (nkeys + 1) * sizeof *keys);
	if (!keys)
		exit(2);
	keys[nkeys++] = k;
	return 0;
}

static struct line *lines;
static size_t nlines, cap;

static int load(FILE *f, const char *name)
{
	char *s = NULL;
	size_t size = 0;
	ssize_t n;
	while ((n = getdelim(&s, &size, delim, f)) > 0) {
		if (nlines == cap) {
			cap = cap ? cap * 2 : 1024;
			lines = realloc(lines, cap * sizeof *lines);
			if (!lines)
				exit(2);
		}
		if (s[n - 1] == delim)
			n--;
		lines[nlines].s = malloc(n + 1);
		if (!lines[nlines].s)
			exit(2);
		memcpy(lines[nlines].s, s, n);
		lines[nlines].s[n] = 0;
		lines[nlines++].len = n;
	}
	free(s);
	if (ferror(f)) {
		dprintf(2, "sort: read failed: %s: %s\n", name, strerror(errno));
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *out_name = NULL, *p;
	FILE *f, *out;
	size_t i;
	int c, check = 0, j, has_key_opts;
	argv[0] = "sort";
	while ((c = getopt(argc, argv, "bdfhinrMsucCo:t:k:zS:T:")) != -1) {
		switch (c) {
		case 'b': gopts |= O_BLANK | O_BEND; break;
		case 'd': gopts |= O_DICT; break;
		case 'f': gopts |= O_FOLD; break;
		case 'h': gopts |= O_HUMAN; break;
		case 'i': gopts |= O_NOPR; break;
		case 'n': gopts |= O_NUM; break;
		case 'r': gopts |= O_REV; break;
		case 'M': break;
		case 's': stable = 1; break;
		case 'u': unique = 1; break;
		case 'c': check = 1; break;
		case 'C': check = 2; break;
		case 'o': out_name = optarg; break;
		case 'z': delim = 0; break;
		case 'S': case 'T': break;
		case 't':
			if (strlen(optarg) != 1) {
				dprintf(2, "sort: multi-character tab '%s'\n", optarg);
				return 2;
			}
			tab = (unsigned char)*optarg;
			break;
		case 'k':
			if (add_key(optarg) < 0) {
				dprintf(2, "sort: invalid number at field start: invalid count at start of '%s'\n", optarg);
				return 2;
			}
			break;
		default:
			dprintf(2, "Try 'sort --help' for more information.\n");
			return 2;
		}
	}
	for (j = 0; j < nkeys; j++) {
		has_key_opts = keys[j].opts;
		if (!has_key_opts)
			keys[j].opts |= gopts;
	}
	if (!nkeys) {
		keys = malloc(sizeof *keys);
		if (!keys)
			return 2;
		keys[0] = (struct key){ 1, 1, 0, 0, gopts };
		nkeys = 1;
	}
	if (optind == argc)
		load(stdin, "-");
	for (j = optind; j < argc; j++) {
		f = strcmp(argv[j], "-") ? fopen(argv[j], "r") : stdin;
		if (!f) {
			dprintf(2, "sort: cannot read: %s: %s\n", argv[j], strerror(errno));
			return 2;
		}
		if (load(f, argv[j]))
			return 2;
		if (f != stdin)
			fclose(f);
	}
	if (check) {
		for (i = 1; i < nlines; i++) {
			c = cmp(&lines[i - 1], &lines[i]);
			if (c > 0 || (unique && c == 0)) {
				p = optind < argc ? argv[optind] : "-";
				if (check == 1)
					dprintf(2, "sort: %s:%lu: disorder: %.*s\n", p, (unsigned long)i + 1, (int)lines[i].len, lines[i].s);
				return 1;
			}
		}
		return 0;
	}
	qsort(lines, nlines, sizeof *lines, cmp);
	out = stdout;
	if (out_name && strcmp(out_name, "-") && !(out = fopen(out_name, "w"))) {
		dprintf(2, "sort: open failed: %s: %s\n", out_name, strerror(errno));
		return 2;
	}
	for (i = 0; i < nlines; i++) {
		if (unique && i && !key_cmp(&lines[i - 1], &lines[i]))
			continue;
		fwrite(lines[i].s, 1, lines[i].len, out);
		fputc(delim, out);
	}
	if (fflush(out) || (out != stdout && fclose(out))) {
		dprintf(2, "sort: write failed: %s: %s\n", out_name ? out_name : "standard output", strerror(errno));
		return 2;
	}
	return 0;
}
