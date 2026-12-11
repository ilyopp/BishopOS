#include <math.h>
#include <stdint.h>
#include <string.h>

static uint64_t dbits(double x)
{
	uint64_t u;
	memcpy(&u, &x, 8);
	return u;
}

static double bitsd(uint64_t u)
{
	double x;
	memcpy(&x, &u, 8);
	return x;
}

int __signbit(double x)
{
	return (int)(dbits(x) >> 63);
}

int __signbitf(float x)
{
	uint32_t u;
	memcpy(&u, &x, 4);
	return (int)(u >> 31);
}

double fabs(double x)
{
	return bitsd(dbits(x) & ~(1ULL << 63));
}

float fabsf(float x)
{
	uint32_t u;
	memcpy(&u, &x, 4);
	u &= 0x7fffffff;
	memcpy(&x, &u, 4);
	return x;
}

long double fabsl(long double x)
{
	return x < 0 ? -x : x;
}

double ldexp(double x, int e)
{
	return (double)ldexpl(x, e);
}

float ldexpf(float x, int e)
{
	return (float)ldexpl(x, e);
}

double frexp(double x, int *e)
{
	uint64_t u = dbits(x);
	int ex = (int)(u >> 52 & 0x7ff);
	if (!ex) {
		if (!(u << 1)) {
			*e = 0;
			return x;
		}
		x = frexp(x * 0x1p64, e);
		*e -= 64;
		return x;
	}
	if (ex == 0x7ff) {
		*e = 0;
		return x;
	}
	*e = ex - 1022;
	u = (u & 0x800fffffffffffffULL) | (1022ULL << 52);
	return bitsd(u);
}

double trunc(double x)
{
	uint64_t u = dbits(x);
	int ex = (int)(u >> 52 & 0x7ff) - 1023;
	if (ex >= 52)
		return x;
	if (ex < 0)
		return bitsd(u & (1ULL << 63));
	return bitsd(u & ~((1ULL << (52 - ex)) - 1));
}

double floor(double x)
{
	double t = trunc(x);
	return t > x ? t - 1 : t;
}

double ceil(double x)
{
	double t = trunc(x);
	return t < x ? t + 1 : t;
}

double round(double x)
{
	double t = trunc(x);
	if (fabs(x - t) >= 0.5)
		t += x < 0 ? -1 : 1;
	return t;
}

double modf(double x, double *ip)
{
	double t = trunc(x);
	*ip = t;
	if (isinf(x))
		return bitsd(dbits(x) & (1ULL << 63));
	return x - t;
}


long double __exp2_core(long double);
long double __f2xm1(long double);

double fmod(double x, double y)
{
	return (double)fmodl(x, y);
}

static long double x87_exp2(long double x)
{
	if (x != x)
		return x;
	if (x > 16384)
		return 1.0L / 0.0L;
	if (x < -16500)
		return 0;
	return __exp2_core(x);
}

static const uint32_t two_over_pi[40] = {
	0xa2f9836e, 0x4e441529, 0xfc2757d1, 0xf534ddc0, 0xdb629599, 0x3c439041,
	0xfe5163ab, 0xdebbc561, 0xb7246e3a, 0x424dd2e0, 0x06492eea, 0x09d1921c,
	0xfe1deb1c, 0xb129a73e, 0xe88235f5, 0x2ebb4484, 0xe99c7026, 0xb45f7e41,
	0x3991d639, 0x835339f4, 0x9c845f8b, 0xbdf9283b, 0x1ff897ff, 0xde05980f,
	0xef2f118b, 0x5a0a6d1f, 0x6d367ecf, 0x27cb09b7, 0x4f463f66, 0x9e5fea2d,
	0x7527bac7, 0xebe5f17b, 0x3d0739f7, 0x8a5292ea, 0x6bfb5fb1, 0x1f8d5d08,
	0x56033046, 0xfc7b6bab, 0xf0cfbc20, 0x9af4361d,
};

static uint32_t pi_bits(int off)
{
	int w = off / 32, b = off % 32;
	uint32_t hi = w < 40 ? two_over_pi[w] : 0, lo = w + 1 < 40 ? two_over_pi[w + 1] : 0;
	return b ? hi << b | lo >> (32 - b) : hi;
}

static uint64_t q_bits(const uint32_t *q, int n, int p)
{
	uint64_t r = 0;
	int i;
	for (i = 63; i >= 0; i--) {
		int b = p + i;
		r = r << 1 | (b / 32 < n ? (q[b / 32] >> (b % 32)) & 1 : 0);
	}
	return r;
}

static int rem_pio2(double x, long double *r)
{
	uint64_t u = dbits(x), m, hi, lo, t;
	uint32_t w[7], q[9];
	int e, s, sh, i, j, n, neg = x < 0;
	long double f;
	if (fabs(x) < 0.785398163397448309615) {
		*r = x;
		return 0;
	}
	m = (u & 0xfffffffffffffULL) | 1ULL << 52;
	e = (int)(u >> 52 & 0x7ff) - 1075;
	s = e - 1 < 1 ? 1 : e - 1;
	for (i = 0; i < 7; i++)
		w[6 - i] = pi_bits(s - 1 + 32 * i);
	for (i = 0; i < 9; i++)
		q[i] = 0;
	for (i = 0; i < 2; i++) {
		uint32_t mi = i ? (uint32_t)(m >> 32) : (uint32_t)m;
		for (t = 0, j = 0; j < 7; j++) {
			t += (uint64_t)mi * w[j] + q[i + j];
			q[i + j] = (uint32_t)t;
			t >>= 32;
		}
		for (j = i + 7; t && j < 9; j++) {
			t += q[j];
			q[j] = (uint32_t)t;
			t >>= 32;
		}
	}
	sh = s + 223 - e;
	n = (int)(q_bits(q, 9, sh) & 3);
	hi = q_bits(q, 9, sh - 64);
	lo = q_bits(q, 9, sh - 128);
	if (hi >> 63) {
		n++;
		lo = ~lo + 1;
		hi = ~hi + !lo;
		f = -((long double)hi * 0x1p-64L + (long double)lo * 0x1p-128L);
	} else {
		f = (long double)hi * 0x1p-64L + (long double)lo * 0x1p-128L;
	}
	f *= 1.57079632679489661923132169163975144L;
	*r = neg ? -f : f;
	return (neg ? -n : n) & 3;
}

double sin(double x)
{
	long double r;
	if (isinf(x))
		return x - x;
	switch (rem_pio2(x, &r)) {
	case 0: return (double)sinl(r);
	case 1: return (double)cosl(r);
	case 2: return (double)-sinl(r);
	default: return (double)-cosl(r);
	}
}

double cos(double x)
{
	long double r;
	if (isinf(x))
		return x - x;
	switch (rem_pio2(x, &r)) {
	case 0: return (double)cosl(r);
	case 1: return (double)-sinl(r);
	case 2: return (double)-cosl(r);
	default: return (double)sinl(r);
	}
}

double tan(double x)
{
	long double r, t;
	int n;
	if (isinf(x))
		return x - x;
	n = rem_pio2(x, &r);
	t = sinl(r) / cosl(r);
	return (double)(n & 1 ? -1 / t : t);
}

double atan2(double y, double x)
{
	return (double)atan2l(y, x);
}

double atan(double x)
{
	return (double)atan2l(x, 1);
}

double asin(double x)
{
	if (x > 1 || x < -1)
		return (x - x) / (x - x);
	return (double)atan2l(x, sqrt((1 - x) * (1 + x)));
}

double acos(double x)
{
	if (x > 1 || x < -1)
		return (x - x) / (x - x);
	return (double)atan2l(sqrt((1 - x) * (1 + x)), x);
}

double exp2(double x)
{
	return (double)x87_exp2(x);
}

double exp(double x)
{
	return (double)x87_exp2(x * 1.4426950408889634073599246810019L);
}

double log2(double x)
{
	if (x < 0)
		return (x - x) / (x - x);
	if (x == 0)
		return -1.0 / 0.0;
	return (double)log2l(x);
}

double log(double x)
{
	if (x < 0 || x != x)
		return x < 0 ? (x - x) / (x - x) : x;
	if (x == 0)
		return -1.0 / 0.0;
	return (double)(log2l(x) * 0.69314718055994530941723212145818L);
}

double log10(double x)
{
	if (x < 0 || x != x)
		return x < 0 ? (x - x) / (x - x) : x;
	if (x == 0)
		return -1.0 / 0.0;
	return (double)(log2l(x) * 0.30102999566398119521373889472449L);
}

static long double expm1l_(long double x)
{
	long double y = x * 1.4426950408889634073599246810019L;
	if (y > -1 && y < 1)
		return __f2xm1(y);
	return x87_exp2(y) - 1;
}

double expm1(double x)
{
	return (double)expm1l_(x);
}

double pow(double x, double y)
{
	int neg = __signbit(x), odd = 0;
	long double r;
	double ax = fabs(x);
	if (y == 0 || x == 1)
		return 1;
	if (x != x || y != y)
		return x + y;
	if (ax == 1 && isinf(y))
		return 1;
	if (neg) {
		if (x != 0 && !isinf(x) && trunc(y) != y)
			return (x - x) / (x - x);
		odd = fabs(y) < 9007199254740992.0 && trunc(y) == y && fmod(y, 2) != 0;
	}
	if (ax == 0)
		r = y < 0 ? 1.0L / 0.0L : 0;
	else if (isinf(ax))
		r = y < 0 ? 0 : 1.0L / 0.0L;
	else
		r = x87_exp2(y * log2l(ax));
	return odd ? -(double)r : (double)r;
}

double sinh(double x)
{
	long double t;
	if (x == 0 || x != x)
		return x;
	if (fabs(x) < 1) {
		t = expm1l_(x);
		return (double)((t + t / (t + 1)) / 2);
	}
	t = x87_exp2(x * 1.4426950408889634073599246810019L);
	return (double)((t - 1 / t) / 2);
}

double cosh(double x)
{
	long double e = x87_exp2(fabs(x) * 1.4426950408889634073599246810019L);
	return (double)((e + 1 / e) / 2);
}

double tanh(double x)
{
	long double t;
	if (x == 0 || x != x)
		return x;
	if (x > 22)
		return 1;
	if (x < -22)
		return -1;
	t = expm1l_(2 * (long double)x);
	return (double)(t / (t + 2));
}

double hypot(double x, double y)
{
	long double a = fabs(x), b = fabs(y), t;
	if (isinf(x) || isinf(y))
		return 1.0 / 0.0;
	if (a < b) {
		t = a;
		a = b;
		b = t;
	}
	if (a == 0 || a != a || b != b)
		return (double)(a + b);
	t = b / a;
	return (double)(a * sqrt((double)(1 + t * t)));
}

double cbrt(double x)
{
	double r;
	if (x == 0 || x != x || isinf(x))
		return x;
	r = (double)x87_exp2(log2l(fabs(x)) / 3);
	r = r - (r * r * r - fabs(x)) / (3 * r * r);
	return x < 0 ? -r : r;
}

float sqrtf(float x)
{
	return (float)sqrt(x);
}

float sinf(float x)
{
	return (float)sin(x);
}

float cosf(float x)
{
	return (float)cos(x);
}

float expf(float x)
{
	return (float)exp(x);
}

float logf(float x)
{
	return (float)log(x);
}

float powf(float x, float y)
{
	return (float)pow(x, y);
}
