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

long double ldexpl(long double x, int e)
{
	long double r;
	__asm__("fscale" : "=t"(r) : "0"(x), "u"((long double)e));
	return r;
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

double fmod(double x, double y)
{
	long double r;
	__asm__("1: fprem\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b" : "=t"(r) : "0"((long double)x), "u"((long double)y) : "ax", "cc");
	return (double)r;
}

double sqrt(double x)
{
	double r;
	__asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
	return r;
}

static long double x87_sin(long double x)
{
	long double r;
	__asm__("fsin" : "=t"(r) : "0"(x));
	return r;
}

static long double x87_cos(long double x)
{
	long double r;
	__asm__("fcos" : "=t"(r) : "0"(x));
	return r;
}

static long double x87_atan2(long double y, long double x)
{
	long double r;
	__asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
	return r;
}

static long double x87_log2(long double x)
{
	long double r;
	__asm__("fld1\n\tfxch\n\tfyl2x" : "=t"(r) : "0"(x));
	return r;
}

static long double x87_exp2(long double x)
{
	long double i, f, r;
	if (x != x)
		return x;
	if (x > 16384)
		return 1.0L / 0.0L;
	if (x < -16500)
		return 0;
	__asm__("frndint" : "=t"(i) : "0"(x));
	f = x - i;
	__asm__("f2xm1" : "=t"(r) : "0"(f));
	return ldexpl(r + 1, (int)i);
}

static int big_arg(double x)
{
	return fabs(x) >= 9.2e18;
}

double sin(double x)
{
	return big_arg(x) ? (isinf(x) ? x - x : (double)x87_sin(fmod(x, 2 * M_PI))) : (double)x87_sin(x);
}

double cos(double x)
{
	return big_arg(x) ? (isinf(x) ? x - x : (double)x87_cos(fmod(x, 2 * M_PI))) : (double)x87_cos(x);
}

double tan(double x)
{
	long double s, c;
	if (big_arg(x)) {
		if (isinf(x))
			return x - x;
		x = fmod(x, 2 * M_PI);
	}
	s = x87_sin(x);
	c = x87_cos(x);
	return (double)(s / c);
}

double atan2(double y, double x)
{
	return (double)x87_atan2(y, x);
}

double atan(double x)
{
	return (double)x87_atan2(x, 1);
}

double asin(double x)
{
	if (x > 1 || x < -1)
		return (x - x) / (x - x);
	return (double)x87_atan2(x, sqrt((1 - x) * (1 + x)));
}

double acos(double x)
{
	if (x > 1 || x < -1)
		return (x - x) / (x - x);
	return (double)x87_atan2(sqrt((1 - x) * (1 + x)), x);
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
	return (double)x87_log2(x);
}

double log(double x)
{
	if (x < 0 || x != x)
		return x < 0 ? (x - x) / (x - x) : x;
	if (x == 0)
		return -1.0 / 0.0;
	return (double)(x87_log2(x) * 0.69314718055994530941723212145818L);
}

double log10(double x)
{
	if (x < 0 || x != x)
		return x < 0 ? (x - x) / (x - x) : x;
	if (x == 0)
		return -1.0 / 0.0;
	return (double)(x87_log2(x) * 0.30102999566398119521373889472449L);
}

double pow(double x, double y)
{
	int odd = 0;
	long double r;
	if (y == 0 || x == 1)
		return 1;
	if (x != x || y != y)
		return x + y;
	if (x < 0) {
		if (trunc(y) != y)
			return (x - x) / (x - x);
		odd = fabs(y) < 9007199254740992.0 && fmod(y, 2) != 0;
		x = -x;
	}
	if (x == 0) {
		r = y < 0 ? 1.0L / 0.0L : 0;
	} else if (isinf(x)) {
		r = y < 0 ? 0 : 1.0L / 0.0L;
	} else {
		r = x87_exp2(y * x87_log2(x));
	}
	return odd ? -(double)r : (double)r;
}

double sinh(double x)
{
	long double e = x87_exp2(x * 1.4426950408889634073599246810019L);
	return (double)((e - 1 / e) / 2);
}

double cosh(double x)
{
	long double e = x87_exp2(x * 1.4426950408889634073599246810019L);
	return (double)((e + 1 / e) / 2);
}

double tanh(double x)
{
	long double e;
	if (x > 22)
		return 1;
	if (x < -22)
		return -1;
	e = x87_exp2(2 * x * 1.4426950408889634073599246810019L);
	return (double)((e - 1) / (e + 1));
}

double hypot(double x, double y)
{
	long double a = x, b = y;
	if (isinf(x) || isinf(y))
		return 1.0 / 0.0;
	return (double)sqrt((double)(a * a + b * b));
}

double cbrt(double x)
{
	double r;
	if (x == 0 || x != x || isinf(x))
		return x;
	r = (double)x87_exp2(x87_log2(fabs(x)) / 3);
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
