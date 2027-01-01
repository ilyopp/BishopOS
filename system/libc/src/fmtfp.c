#include <stdlib.h>
#include <string.h>

struct buf {
	char *s;
	size_t len, cap;
	int bad;
};

static void put(struct buf *b, const char *s, size_t n)
{
	if (b->bad)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t c = b->cap ? b->cap : 64;
		char *p;
		while (c < b->len + n + 1)
			c *= 2;
		p = realloc(b->s, c);
		if (!p) {
			b->bad = 1;
			return;
		}
		b->s = p;
		b->cap = c;
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

static void putc_(struct buf *b, char c)
{
	put(b, &c, 1);
}

static char *exact(long double v, int *point)
{
	union {
		long double f;
		struct {
			unsigned long long m;
			unsigned short se;
		} p;
	} u;
	unsigned int *d;
	unsigned long long m, t;
	int e, i, k, n, cap, mul, steps;
	char *s, *q;
	u.f = v;
	m = u.p.m;
	e = (u.p.se & 0x7fff ? u.p.se & 0x7fff : 1) - 16383 - 63;
	*point = e < 0 ? -e : 0;
	if (!m)
		return strdup("0");
	steps = e < 0 ? -e : e;
	cap = 4 + steps / 9 + steps * 7 / 90 + 2;
	d = malloc(cap * sizeof *d);
	if (!d)
		return NULL;
	d[0] = m % 1000000000u;
	d[1] = (m / 1000000000u) % 1000000000u;
	d[2] = m / 1000000000000000000ull;
	n = d[2] ? 3 : d[1] ? 2 : 1;
	while (steps > 0) {
		k = steps > 13 ? 13 : steps;
		steps -= k;
		for (mul = 1, i = 0; i < k; i++)
			mul *= e < 0 ? 5 : 2;
		for (t = 0, i = 0; i < n; i++) {
			t += (unsigned long long)d[i] * (unsigned)mul;
			d[i] = t % 1000000000u;
			t /= 1000000000u;
		}
		while (t) {
			d[n++] = t % 1000000000u;
			t /= 1000000000u;
		}
	}
	s = malloc(n * 9 + 1);
	if (!s) {
		free(d);
		return NULL;
	}
	q = s;
	for (i = n - 1; i >= 0; i--) {
		char tmp[9];
		unsigned int x = d[i];
		for (k = 8; k >= 0; k--) {
			tmp[k] = '0' + x % 10;
			x /= 10;
		}
		k = 0;
		if (i == n - 1)
			while (k < 8 && tmp[k] == '0')
				k++;
		memcpy(q, tmp + k, 9 - k);
		q += 9 - k;
	}
	*q = 0;
	free(d);
	return s;
}

static char *round_digits(const char *digits, int keep, int *carry)
{
	int len = strlen(digits), i, up;
	char *r = malloc((keep > 0 ? keep : 0) + 2);
	const char *rest;
	*carry = 0;
	if (!r)
		return NULL;
	if (keep >= len) {
		memcpy(r, digits, len);
		memset(r + len, '0', keep - len);
		r[keep] = 0;
		return r;
	}
	if (keep < 0) {
		r[0] = 0;
		return r;
	}
	memcpy(r, digits, keep);
	r[keep] = 0;
	up = digits[keep] > '5';
	if (digits[keep] == '5') {
		for (rest = digits + keep + 1; *rest == '0'; rest++)
			;
		up = *rest || (keep ? (r[keep - 1] - '0') & 1 : 0);
	}
	if (up) {
		for (i = keep - 1; i >= 0; i--) {
			if (r[i] == '9') {
				r[i] = '0';
				continue;
			}
			r[i]++;
			break;
		}
		if (i < 0)
			*carry = 1;
	}
	return r;
}

static void fixed(struct buf *b, const char *digits, int point, int prec, int alt)
{
	int len = strlen(digits), ilen = len - point, carry, i;
	struct buf all = { 0 };
	char *r;
	if (ilen <= 0) {
		for (i = 0; i <= -ilen; i++)
			putc_(&all, '0');
		ilen = 1;
	}
	put(&all, digits, len);
	if (all.bad || !(r = round_digits(all.s, ilen + prec, &carry))) {
		b->bad = 1;
		free(all.s);
		return;
	}
	if (carry)
		putc_(b, '1');
	put(b, r, ilen);
	if (prec || alt)
		putc_(b, '.');
	put(b, r + ilen, strlen(r + ilen));
	free(r);
	free(all.s);
}

static int sci_exp(const char *digits, int point)
{
	int len = strlen(digits), i;
	for (i = 0; digits[i] == '0' && i < len - 1; i++)
		;
	return len - point - i - 1;
}

static void sci(struct buf *b, const char *digits, int point, int prec, int alt, char e)
{
	const char *s = digits;
	int x = sci_exp(digits, point), carry, n = 2, k;
	char *r, buf[16], tmp[8];
	while (*s == '0' && s[1])
		s++;
	r = round_digits(s, prec + 1, &carry);
	if (!r) {
		b->bad = 1;
		return;
	}
	if (carry) {
		x++;
		memmove(r + 1, r, prec + 1);
		r[0] = '1';
		r[prec + 1] = 0;
	}
	if (!strcmp(digits, "0"))
		x = 0;
	putc_(b, r[0]);
	if (prec || alt)
		putc_(b, '.');
	put(b, r + 1, strlen(r + 1));
	free(r);
	buf[0] = e;
	buf[1] = x < 0 ? '-' : '+';
	if (x < 0)
		x = -x;
	if (x < 10)
		buf[n++] = '0';
	for (k = 0; x || !k; x /= 10)
		tmp[k++] = '0' + x % 10;
	while (k)
		buf[n++] = tmp[--k];
	put(b, buf, n);
}

static void strip_zeros(struct buf *b)
{
	char *dot = strchr(b->s, '.'), *e;
	size_t tail, n, i;
	if (!dot)
		return;
	e = strpbrk(dot, "eE");
	tail = e ? strlen(e) : 0;
	n = e ? (size_t)(e - b->s) : b->len;
	i = n;
	while (i > (size_t)(dot - b->s) && b->s[i - 1] == '0')
		i--;
	if (i == (size_t)(dot - b->s) + 1)
		i--;
	memmove(b->s + i, b->s + n, tail + 1);
	b->len = i + tail;
}

int __fp_neg(long double v)
{
	union {
		long double f;
		struct {
			unsigned long long m;
			unsigned short se;
		} p;
	} u;
	u.f = v;
	return u.p.se >> 15;
}

char *__fmt_fp(long double v, char conv, int prec, int alt)
{
	struct buf b = { 0 };
	int upper = conv == 'F' || conv == 'E' || conv == 'G', point;
	char lc = conv | 32, *digits;
	if (prec < 0)
		prec = 6;
	if (v < 0)
		v = -v;
	if (v != v || v - v != 0)
		return strdup(v != v ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf"));
	if (!(digits = exact(v, &point)))
		return NULL;
	if (lc == 'f') {
		fixed(&b, digits, point, prec, alt);
	} else if (lc == 'e') {
		sci(&b, digits, point, prec, alt, upper ? 'E' : 'e');
	} else {
		int p = prec ? prec : 1, x;
		struct buf t = { 0 };
		sci(&t, digits, point, p - 1, 0, 'e');
		x = t.bad ? 0 : atoi(strchr(t.s, 'e') + 1);
		b.bad = t.bad;
		free(t.s);
		if (p > x && x >= -4)
			fixed(&b, digits, point, p - 1 - x, alt);
		else
			sci(&b, digits, point, p - 1, alt, upper ? 'E' : 'e');
		if (!alt && !b.bad)
			strip_zeros(&b);
	}
	free(digits);
	if (b.bad) {
		free(b.s);
		return NULL;
	}
	return b.s;
}

char *__fmt_hex(double v, int upper, int prec, int alt)
{
	union {
		double d;
		unsigned long long u;
	} b;
	const char *hex = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	unsigned long long m;
	int e, lead, n, i;
	char *s = malloc(48), *p;
	if (!s)
		return NULL;
	b.d = v;
	m = b.u & 0xfffffffffffffULL;
	e = (int)(b.u >> 52 & 0x7ff);
	if (e) {
		lead = 1;
		e -= 1023;
	} else {
		lead = 0;
		e = m ? -1022 : 0;
	}
	n = 13;
	if (prec >= 0 && prec < 13) {
		int drop = (13 - prec) * 4;
		unsigned long long rest = m & ((1ULL << drop) - 1), half = 1ULL << (drop - 1);
		m >>= drop;
		if (rest > half || (rest == half && ((m & 1) || (!prec && (lead & 1)))))
			m++;
		if (m >> (prec * 4)) {
			m &= (1ULL << (prec * 4)) - 1;
			lead++;
		}
		n = prec;
	}
	p = s;
	*p++ = '0';
	*p++ = upper ? 'X' : 'x';
	*p++ = '0' + lead;
	if (prec < 0)
		while (n && !(m & 0xf)) {
			m >>= 4;
			n--;
		}
	if (n || alt)
		*p++ = '.';
	for (i = n - 1; i >= 0; i--)
		*p++ = hex[(m >> (i * 4)) & 0xf];
	for (i = n; i < prec; i++)
		*p++ = '0';
	*p++ = upper ? 'P' : 'p';
	*p++ = e < 0 ? '-' : '+';
	if (e < 0)
		e = -e;
	if (e >= 1000)
		*p++ = '0' + e / 1000;
	if (e >= 100)
		*p++ = '0' + e / 100 % 10;
	if (e >= 10)
		*p++ = '0' + e / 10 % 10;
	*p++ = '0' + e % 10;
	*p = 0;
	return s;
}
