#ifndef _MATH_H
#define _MATH_H

#ifdef __TINYC__
#define HUGE_VAL  ((double)__inf__)
#define HUGE_VALF __inf__
#define HUGE_VALL ((long double)__inf__)
#define INFINITY  __inf__
#define NAN       __nan__
#else
#define HUGE_VAL  __builtin_huge_val()
#define HUGE_VALF __builtin_huge_valf()
#define HUGE_VALL __builtin_huge_vall()
#define INFINITY  __builtin_inff()
#define NAN       __builtin_nanf("")
#endif

#define isnan(x)    ((x) != (x))
#define isinf(x)    (!isnan(x) && isnan((x) - (x)))
#define isfinite(x) (!isnan((x) - (x)))
#define signbit(x)  (sizeof(x) == sizeof(float) ? __signbitf(x) : __signbit(x))

int __signbit(double);
int __signbitf(float);

#define M_E        2.7182818284590452354
#define M_LOG2E    1.4426950408889634074
#define M_LOG10E   0.43429448190325182765
#define M_LN2      0.69314718055994530942
#define M_LN10     2.30258509299404568402
#define M_PI       3.14159265358979323846
#define M_PI_2     1.57079632679489661923
#define M_PI_4     0.78539816339744830962
#define M_1_PI     0.31830988618379067154
#define M_2_PI     0.63661977236758134308
#define M_SQRT2    1.41421356237309504880
#define M_SQRT1_2  0.70710678118654752440

double sin(double);
double cos(double);
double tan(double);
double asin(double);
double acos(double);
double atan(double);
double atan2(double, double);
double sinh(double);
double cosh(double);
double tanh(double);
double exp(double);
double exp2(double);
double expm1(double);
double log(double);
double log10(double);
double log2(double);
double pow(double, double);
double hypot(double, double);
double cbrt(double);
float sqrtf(float);
float sinf(float);
float cosf(float);
float expf(float);
float logf(float);
float powf(float, float);
double fabs(double);
double floor(double);
double ceil(double);
double trunc(double);
double round(double);
double fmod(double, double);
double sqrt(double);
double ldexp(double, int);
double frexp(double, int *);
double modf(double, double *);
long double ldexpl(long double, int);
long double fabsl(long double);
long double sinl(long double);
long double cosl(long double);
long double atan2l(long double, long double);
long double log2l(long double);
long double fmodl(long double, long double);
float fabsf(float);
float ldexpf(float, int);

#endif
