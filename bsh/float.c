#include <stdlib.h>
#include <string.h>
#include "bsh.h"

struct big {
	unsigned int *d;
	int n, cap;
};

static void big_mul(struct big *b, unsigned int m)
{
	unsigned long long carry = 0, t;
	int i;
	for (i = 0; i < b->n; i++) {
		t = (unsigned long long)b->d[i] * m + carry;
		b->d[i] = t % 1000000000u;
		carry = t / 1000000000u;
	}
	while (carry) {
		if (b->n == b->cap) {
			b->cap = b->cap ? b->cap * 2 : 8;
			b->d = xrealloc(b->d, b->cap * sizeof *b->d);
		}
		b->d[b->n++] = carry % 1000000000u;
		carry /= 1000000000u;
	}
}

static char *big_str(struct big *b)
{
	struct sbuf s = { 0 };
	char buf[16];
	int i, k;
	if (!b->n)
		return xstrdup("0");
	for (i = b->n - 1; i >= 0; i--) {
		unsigned int v = b->d[i];
		for (k = 8; k >= 0; k--) {
			buf[k] = '0' + v % 10;
			v /= 10;
		}
		buf[9] = 0;
		if (i == b->n - 1) {
			char *p = buf;
			while (*p == '0' && p[1])
				p++;
			sb_puts(&s, p);
		} else {
			sb_puts(&s, buf);
		}
	}
	return sb_take(&s);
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
	struct big b = { 0 };
	unsigned long long m;
	int e, i;
	char *s;
	u.f = v;
	m = u.p.m;
	e = (u.p.se & 0x7fff) - 16383 - 63;
	if (!m) {
		*point = 0;
		return xstrdup("0");
	}
	b.cap = 8;
	b.d = xmalloc(b.cap * sizeof *b.d);
	b.d[0] = m % 1000000000u;
	b.d[1] = (m / 1000000000u) % 1000000000u;
	b.d[2] = m / 1000000000000000000ull;
	b.n = b.d[2] ? 3 : b.d[1] ? 2 : 1;
	if (e >= 0) {
		for (i = 0; i < e; i++)
			big_mul(&b, 2);
		*point = 0;
	} else {
		for (i = 0; i < -e; i++)
			big_mul(&b, 5);
		*point = -e;
	}
	s = big_str(&b);
	free(b.d);
	return s;
}

static long double exact_big(unsigned long long m, int e10)
{
	unsigned int *d = xmalloc(((e10 * 10) / 32 + 8) * sizeof *d);
	unsigned long long t, top;
	int n = 2, i, bits, shift;
	long double v;
	d[0] = (unsigned int)m;
	d[1] = (unsigned int)(m >> 32);
	for (; e10 > 0; e10--) {
		t = 0;
		for (i = 0; i < n; i++) {
			t += (unsigned long long)d[i] * 10;
			d[i] = (unsigned int)t;
			t >>= 32;
		}
		if (t)
			d[n++] = (unsigned int)t;
	}
	while (n > 1 && !d[n - 1])
		n--;
	for (bits = 32; bits > 0 && !(d[n - 1] >> (bits - 1)); bits--)
		;
	bits += (n - 1) * 32;
	shift = bits > 64 ? bits - 64 : 0;
	top = 0;
	for (i = 0; i < 64 && i < bits; i++) {
		int b = bits - 1 - i;
		top = (top << 1) | ((d[b / 32] >> (b % 32)) & 1);
	}
	if (shift) {
		int b = shift - 1, sticky = 0, half = (d[b / 32] >> (b % 32)) & 1;
		for (i = 0; i < b && !sticky; i++)
			sticky = (d[i / 32] >> (i % 32)) & 1;
		if (half && (sticky || (top & 1))) {
			top++;
			if (!top) {
				top = 1ull << 63;
				shift++;
			}
		}
	}
	free(d);
	v = (long double)top;
	while (shift >= 32) {
		v *= 4294967296.0L;
		shift -= 32;
	}
	while (shift--)
		v *= 2;
	return v;
}

static int parse(const char *s, long double *out)
{
	const char *p = s;
	unsigned long long m = 0;
	long double v, scale = 1, base = 10;
	int neg = 0, e10 = 0, digits = 0, any = 0, eneg = 0, ex = 0;
	unsigned int k;
	if (*p == '\'' || *p == '"') {
		*out = (unsigned char)p[1];
		return 0;
	}
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '-' || *p == '+')
		neg = *p++ == '-';
	if (!strncmp(p, "inf", 3) || !strncmp(p, "INF", 3)) {
		*out = neg ? -1.0L / 0.0L : 1.0L / 0.0L;
		p += 3;
		if (!strcmp(p, "inity") || !strcmp(p, "INITY"))
			p += 5;
		return *p ? -1 : 0;
	}
	if (!strncmp(p, "nan", 3) || !strncmp(p, "NAN", 3)) {
		*out = 0.0L / 0.0L;
		return p[3] ? -1 : 0;
	}
	for (; *p >= '0' && *p <= '9'; p++, any = 1) {
		if (digits < 19) {
			m = m * 10 + *p - '0';
			if (m)
				digits++;
		} else {
			e10++;
		}
	}
	if (*p == '.') {
		for (p++; *p >= '0' && *p <= '9'; p++, any = 1) {
			if (digits < 19) {
				m = m * 10 + *p - '0';
				if (m)
					digits++;
				e10--;
			}
		}
	}
	if (any && (*p == 'e' || *p == 'E')) {
		const char *q = p + 1;
		if (*q == '-' || *q == '+')
			eneg = *q++ == '-';
		if (*q >= '0' && *q <= '9') {
			for (; *q >= '0' && *q <= '9'; q++)
				if (ex < 100000)
					ex = ex * 10 + *q - '0';
			e10 += eneg ? -ex : ex;
			p = q;
		}
	}
	v = m;
	if (e10 > 0 && m && e10 < 5000) {
		*out = neg ? -exact_big(m, e10) : exact_big(m, e10);
		return !any || *p ? -1 : 0;
	}
	k = e10 < 0 ? -e10 : e10;
	while (k) {
		if (k & 1)
			scale *= base;
		base *= base;
		k >>= 1;
	}
	v = e10 < 0 ? v / scale : v * scale;
	*out = neg ? -v : v;
	return !any || *p ? -1 : 0;
}

static char *round_digits(const char *digits, int keep, int *carry)
{
	int len = strlen(digits), i, up;
	char *r = xmalloc(keep + 2);
	const char *rest;
	*carry = 0;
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

static void fixed(struct sbuf *b, const char *digits, int point, int prec, int alt)
{
	int len = strlen(digits), ilen = len - point, carry;
	struct sbuf all = { 0 };
	char *r;
	int i;
	if (ilen <= 0) {
		sb_putc(&all, '0');
		for (i = 0; i < -ilen; i++)
			sb_putc(&all, '0');
		sb_puts(&all, digits);
		ilen = 1;
	} else {
		sb_puts(&all, digits);
	}
	sb_putc(&all, 0);
	r = round_digits(all.s, ilen + prec, &carry);
	if (carry)
		sb_putc(b, '1');
	sb_put(b, r, ilen);
	if (prec || alt)
		sb_putc(b, '.');
	sb_puts(b, r + ilen);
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

static void sci(struct sbuf *b, const char *digits, int point, int prec, int alt, char e)
{
	const char *s = digits;
	int x = sci_exp(digits, point), carry;
	char *r, buf[16];
	while (*s == '0' && s[1])
		s++;
	r = round_digits(s, prec + 1, &carry);
	if (carry) {
		x++;
		memmove(r + 1, r, prec + 1);
		r[0] = '1';
		r[prec + 1] = 0;
	}
	if (!strcmp(digits, "0"))
		x = 0;
	sb_putc(b, r[0]);
	if (prec || alt)
		sb_putc(b, '.');
	sb_puts(b, r + 1);
	free(r);
	buf[0] = e;
	buf[1] = x < 0 ? '-' : '+';
	if (x < 0)
		x = -x;
	if (x < 10) {
		buf[2] = '0';
		buf[3] = '0' + x;
		buf[4] = 0;
	} else {
		int n = 2, t = x, k;
		char tmp[8];
		for (k = 0; t; t /= 10)
			tmp[k++] = '0' + t % 10;
		while (k)
			buf[n++] = tmp[--k];
		buf[n] = 0;
	}
	sb_puts(b, buf);
}

void fmt_float(struct sbuf *o, char conv, const char *flags, int width, int prec, const char *arg, int *err)
{
	struct sbuf b = { 0 };
	long double v = 0;
	char *digits, sign = 0;
	int point, upper = conv == 'F' || conv == 'E' || conv == 'G', alt = strchr(flags, '#') != NULL;
	int left = strchr(flags, '-') != NULL, zero = strchr(flags, '0') != NULL && !left, n, i;
	char lc = conv | 32;
	if (arg && *arg && parse(arg, &v) < 0) {
		sherr("printf: %s: invalid number\n", arg);
		*err = 1;
	}
	if (prec < 0)
		prec = 6;
	if (v < 0 || (v == 0 && 1 / v < 0)) {
		sign = '-';
		v = -v;
	} else if (strchr(flags, '+')) {
		sign = '+';
	} else if (strchr(flags, ' ')) {
		sign = ' ';
	}
	if (v != v || v - v != 0) {
		sb_puts(&b, v != v ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf"));
		zero = 0;
	} else {
		digits = exact(v, &point);
		if (lc == 'f') {
			fixed(&b, digits, point, prec, alt);
		} else if (lc == 'e') {
			sci(&b, digits, point, prec, alt, upper ? 'E' : 'e');
		} else {
			int p = prec ? prec : 1, x;
			struct sbuf t = { 0 };
			sci(&t, digits, point, p - 1, 0, 'e');
			x = atoi(strchr(t.s, 'e') + 1);
			free(t.s);
			if (p > x && x >= -4)
				fixed(&b, digits, point, p - 1 - x, alt);
			else
				sci(&b, digits, point, p - 1, alt, upper ? 'E' : 'e');
			if (!alt) {
				char *e = NULL, *dot;
				size_t tail;
				sb_putc(&b, 0);
				b.len--;
				dot = strchr(b.s, '.');
				if (dot) {
					e = strpbrk(dot, "eE");
					tail = e ? strlen(e) : 0;
					n = (e ? e - b.s : (int)b.len);
					i = n;
					while (i > dot - b.s && b.s[i - 1] == '0')
						i--;
					if (i == dot - b.s + 1)
						i--;
					memmove(b.s + i, b.s + n, tail);
					b.len = i + tail;
				}
			}
		}
		free(digits);
	}
	n = b.len + (sign != 0);
	if (!left && !zero)
		for (i = n; i < width; i++)
			sb_putc(o, ' ');
	if (sign)
		sb_putc(o, sign);
	if (zero)
		for (i = n; i < width; i++)
			sb_putc(o, '0');
	sb_put(o, b.s, b.len);
	if (left)
		for (i = n; i < width; i++)
			sb_putc(o, ' ');
	free(b.s);
}
