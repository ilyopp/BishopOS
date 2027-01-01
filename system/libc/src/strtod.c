#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAXDIG 800
#define LIMBS 640

struct big {
	uint32_t d[LIMBS];
	int n;
};

static void big_set(struct big *b, uint32_t v)
{
	b->d[0] = v;
	b->n = v ? 1 : 0;
}

static void big_muladd(struct big *b, uint32_t m, uint32_t a)
{
	uint64_t c = a, t;
	int i;
	for (i = 0; i < b->n; i++) {
		t = (uint64_t)b->d[i] * m + c;
		b->d[i] = (uint32_t)t;
		c = t >> 32;
	}
	if (c && b->n < LIMBS)
		b->d[b->n++] = (uint32_t)c;
}

static void big_pow10(struct big *b, int e)
{
	for (; e >= 9; e -= 9)
		big_muladd(b, 1000000000u, 0);
	while (e-- > 0)
		big_muladd(b, 10, 0);
}

static int big_bits(const struct big *b)
{
	int n = b->n, k = 32;
	if (!n)
		return 0;
	while (!(b->d[n - 1] >> (k - 1)))
		k--;
	return (n - 1) * 32 + k;
}

static int big_bit(const struct big *b, int i)
{
	return i >= 0 && i / 32 < b->n ? (b->d[i / 32] >> (i % 32)) & 1 : 0;
}

static int big_any_below(const struct big *b, int i)
{
	int k;
	for (k = 0; k < i / 32 && k < b->n; k++)
		if (b->d[k])
			return 1;
	return i / 32 < b->n && (i % 32) && (b->d[i / 32] & ((1u << (i % 32)) - 1));
}

static void big_shl(struct big *b, int s)
{
	int w = s / 32, r = s % 32, i;
	if (!b->n)
		return;
	if (b->n + w + 1 > LIMBS)
		w = LIMBS - b->n - 1;
	b->d[b->n + w] = 0;
	for (i = b->n - 1; i >= 0; i--) {
		uint64_t v = (uint64_t)b->d[i] << r;
		b->d[i + w + 1] |= (uint32_t)(v >> 32);
		b->d[i + w] = (uint32_t)v;
	}
	for (i = 0; i < w; i++)
		b->d[i] = 0;
	b->n += w + 1;
	while (b->n && !b->d[b->n - 1])
		b->n--;
}

static int big_cmp_shift(const struct big *a, const struct big *b, int s)
{
	int i, top = big_bits(a), tb = big_bits(b) + s;
	if (top != tb)
		return top > tb ? 1 : -1;
	for (i = top - 1; i >= 0; i--) {
		int x = big_bit(a, i), y = big_bit(b, i - s);
		if (x != y)
			return x > y ? 1 : -1;
	}
	return 0;
}

static void big_sub_shift(struct big *a, const struct big *b, int s)
{
	int64_t borrow = 0, t;
	int i, w = s / 32, r = s % 32;
	for (i = 0; i < a->n; i++) {
		uint64_t v = 0;
		int j = i - w;
		if (j >= 0 && j < b->n)
			v |= (uint64_t)b->d[j] << r;
		if (r && j - 1 >= 0 && j - 1 < b->n)
			v |= (uint64_t)b->d[j - 1] >> (32 - r);
		t = (int64_t)a->d[i] - (int64_t)(uint32_t)v - borrow;
		borrow = t < 0;
		a->d[i] = (uint32_t)t;
	}
	while (a->n && !a->d[a->n - 1])
		a->n--;
}

static long double build(uint64_t mant, int exp2, int neg)
{
	long double v = ldexpl((long double)mant, exp2);
	return neg ? -v : v;
}

static long double finish(uint64_t q, int qbits, int g, int sticky, int e2, int mb, int emin, int emax, int neg)
{
	int lead = qbits - 1 + e2, bits = mb, drop, half, rest;
	uint64_t m;
	if (lead > emax) {
		errno = ERANGE;
		return neg ? -HUGE_VALL : HUGE_VALL;
	}
	if (lead < emin)
		bits = mb - (emin - lead);
	if (bits < 0) {
		errno = ERANGE;
		return neg ? -0.0L : 0.0L;
	}
	drop = qbits - bits;
	if (drop < 0) {
		drop = 0;
		bits = qbits;
	}
	if (!drop) {
		half = g;
		rest = sticky;
	} else {
		half = (int)((q >> (drop - 1)) & 1);
		rest = g || sticky || (drop > 1 && (q & ((1ULL << (drop - 1)) - 1)));
	}
	m = drop >= 64 ? 0 : q >> drop;
	e2 += drop;
	if (half && (rest || (m & 1))) {
		int carry;
		m++;
		carry = bits < 64 ? (int)(m >> bits) : !m;
		if (!m) {
			m = 1ULL << 63;
			e2++;
		}
		if (carry && lead + 1 > emax) {
			errno = ERANGE;
			return neg ? -HUGE_VALL : HUGE_VALL;
		}
	}
	if (!m) {
		errno = ERANGE;
		return neg ? -0.0L : 0.0L;
	}
	if (lead < emin && (half || rest))
		errno = ERANGE;
	return build(m, e2, neg);
}

static long double top_bits(struct big *num, int e2, int sticky, int mb, int emin, int emax, int neg)
{
	int nb = big_bits(num), take = nb < 64 ? nb : 64, i, g;
	uint64_t top = 0;
	for (i = 0; i < take; i++)
		top = top << 1 | (uint64_t)big_bit(num, nb - 1 - i);
	g = nb > 64 ? big_bit(num, nb - 65) : 0;
	if (nb > 65)
		sticky |= big_any_below(num, nb - 65);
	return finish(top, take, g, sticky, e2 + nb - take, mb, emin, emax, neg);
}

static long double from_big(struct big *num, struct big *den, int sticky, int mb, int emin, int emax, int neg)
{
	int nb, db, k, i, qbits = 0, g = 0, extra = 0, b;
	uint64_t q = 0;
	if (!num->n)
		return neg ? -0.0L : 0.0L;
	if (!den)
		return top_bits(num, 0, sticky, mb, emin, emax, neg);
	nb = big_bits(num);
	db = big_bits(den);
	k = 67 + db - nb;
	if (k < 0)
		k = 0;
	big_shl(num, k);
	nb = big_bits(num);
	for (i = nb - db; i >= 0; i--) {
		b = 0;
		if (big_cmp_shift(num, den, i) >= 0) {
			big_sub_shift(num, den, i);
			b = 1;
		}
		if (qbits < 64) {
			q = q << 1 | (uint64_t)b;
			if (q)
				qbits++;
		} else {
			if (extra == 0)
				g = b;
			else
				sticky |= b;
			extra++;
		}
	}
	sticky |= num->n != 0;
	return finish(q, qbits, g, sticky, -k + extra, mb, emin, emax, neg);
}

static long double make_nan(int neg)
{
	union {
		long double f;
		struct {
			uint64_t m;
			uint16_t se;
		} b;
	} u;
	memset(&u, 0, sizeof u);
	u.b.m = 0xc000000000000000ULL;
	u.b.se = neg ? 0xffff : 0x7fff;
	return u.f;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c |= 32;
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int match(const char *s, const char *w)
{
	int i;
	for (i = 0; w[i]; i++)
		if ((s[i] | 32) != w[i])
			return 0;
	return i;
}

static long double convert(const char *s, char **end, int mb, int emin, int emax)
{
	static struct big num, den;
	const char *p = s;
	char digs[MAXDIG];
	int neg = 0, nd = 0, sticky = 0, any = 0, k, lz = 1, i, dot = 0;
	long ex = 0;

	while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
		p++;
	if (*p == '+' || *p == '-')
		neg = *p++ == '-';
	if ((k = match(p, "inf"))) {
		p += k;
		if ((k = match(p, "inity")))
			p += k;
		if (end)
			*end = (char *)p;
		return neg ? -HUGE_VALL : HUGE_VALL;
	}
	if ((k = match(p, "nan"))) {
		p += k;
		if (*p == '(') {
			const char *q = p + 1;
			while ((*q >= '0' && *q <= '9') || ((*q | 32) >= 'a' && (*q | 32) <= 'z') || *q == '_')
				q++;
			if (*q == ')')
				p = q + 1;
		}
		if (end)
			*end = (char *)p;
		return make_nan(neg);
	}
	if (p[0] == '0' && (p[1] | 32) == 'x' && (hexval(p[2]) >= 0 || (p[2] == '.' && hexval(p[3]) >= 0))) {
		int e2 = 0, d;
		p += 2;
		big_set(&num, 0);
		for (;; p++) {
			if (*p == '.' && !dot) {
				dot = 1;
				continue;
			}
			if ((d = hexval(*p)) < 0)
				break;
			any = 1;
			if (num.n < LIMBS - 2) {
				big_muladd(&num, 16, d);
				if (dot)
					e2 -= 4;
			} else {
				sticky |= d != 0;
				if (!dot)
					e2 += 4;
			}
		}
		if ((*p | 32) == 'p') {
			const char *q = p + 1;
			int en = 0;
			if (*q == '+' || *q == '-')
				en = *q++ == '-';
			if (*q >= '0' && *q <= '9') {
				for (; *q >= '0' && *q <= '9'; q++)
					if (ex < 100000)
						ex = ex * 10 + *q - '0';
				p = q;
				e2 += en ? -(int)ex : (int)ex;
			}
		}
		if (end)
			*end = (char *)p;
		if (!num.n)
			return neg ? -0.0L : 0.0L;
		return top_bits(&num, e2, sticky, mb, emin, emax, neg);
	}
	for (;; p++) {
		if (*p == '.' && !dot) {
			dot = 1;
			continue;
		}
		if (*p < '0' || *p > '9')
			break;
		any = 1;
		if (*p == '0' && lz) {
			if (dot)
				ex--;
			continue;
		}
		lz = 0;
		if (nd < MAXDIG) {
			digs[nd++] = *p;
			if (dot)
				ex--;
		} else {
			sticky |= *p != '0';
			if (!dot)
				ex++;
		}
	}
	if (!any) {
		if (end)
			*end = (char *)s;
		return 0;
	}
	if ((*p | 32) == 'e') {
		const char *q = p + 1;
		long v = 0;
		int en = 0;
		if (*q == '+' || *q == '-')
			en = *q++ == '-';
		if (*q >= '0' && *q <= '9') {
			for (; *q >= '0' && *q <= '9'; q++)
				if (v < 1000000)
					v = v * 10 + *q - '0';
			ex += en ? -v : v;
			p = q;
		}
	}
	if (end)
		*end = (char *)p;
	while (nd && digs[nd - 1] == '0') {
		nd--;
		ex++;
	}
	if (!nd)
		return neg ? -0.0L : 0.0L;
	if (ex + nd > 5000) {
		errno = ERANGE;
		return neg ? -HUGE_VALL : HUGE_VALL;
	}
	if (ex + nd < -5000) {
		errno = ERANGE;
		return neg ? -0.0L : 0.0L;
	}
	big_set(&num, 0);
	for (i = 0; i < nd; i++)
		big_muladd(&num, 10, digs[i] - '0');
	if (ex >= 0) {
		big_pow10(&num, (int)ex);
		return from_big(&num, NULL, sticky, mb, emin, emax, neg);
	}
	big_set(&den, 1);
	big_pow10(&den, (int)-ex);
	return from_big(&num, &den, sticky, mb, emin, emax, neg);
}

double strtod(const char *s, char **end)
{
	return (double)convert(s, end, 53, -1022, 1023);
}

float strtof(const char *s, char **end)
{
	return (float)convert(s, end, 24, -126, 127);
}

long double strtold(const char *s, char **end)
{
	return convert(s, end, 64, -16382, 16383);
}
