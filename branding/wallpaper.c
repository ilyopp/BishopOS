#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { double r, g, b; } col;
static col mix(col a, col b, double t) { return (col){ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }
static col mul(col a, double k) { return (col){ a.r * k, a.g * k, a.b * k }; }
static col add(col a, col b) { return (col){ a.r + b.r, a.g + b.g, a.b + b.b }; }
static double cl(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static double ss(double a, double b, double x) { x = cl((x - a) / (b - a)); return x * x * x * (x * (x * 6 - 15) + 10); }
static double lin1(double v) { return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4); }
static col hex(unsigned h) { return (col){ lin1((h >> 16) / 255.), lin1((h >> 8 & 255) / 255.), lin1((h & 255) / 255.) }; }
static double enc(double v) { v = cl(v); return v <= .0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - .055; }
static double rnd(unsigned x, unsigned y, unsigned z) { unsigned h = x * 374761393u + y * 668265263u + z * 2147483647u; h = (h ^ h >> 13) * 1274126177u; h ^= h >> 16; h *= 2246822519u; return ((h ^ h >> 13) & 0xffffff) / 16777216.; }
static int dark;
static double arc(double t, double c, double h, double in, double out)
{
	double d = (t - c) / h;
	return fabs(d) < 1 ? in + (out - in) * sqrt(1 - d * d) : 0;
}
#define NECK 850
#define UNIT 1270.
static double head(double z)
{
	static const double T[] = { .655, .6675, .695, .732, .770, .808, .845, .880, .912, .930 };
	static const double R[] = { .0790, .0785, .0920, .1210, .1330, .1230, .0950, .0590, .0370, .0350 };
	enum { N = sizeof T / sizeof *T };
	double t = .655 + (z - NECK) / UNIT, m[N] = { 0 }, c[N], d[N], h, a, b, r;
	int i;
	if (t < .655 || t > 1) return -1;
	c[0] = d[0] = 0;
	for (i = 1; i < N - 1; i++) {
		double h0 = T[i] - T[i - 1], h1 = T[i + 1] - T[i], p = h0 / (h0 + h1) * c[i - 1] + 2;
		c[i] = (h0 / (h0 + h1) - 1) / p;
		d[i] = (6 * ((R[i + 1] - R[i]) / h1 - (R[i] - R[i - 1]) / h0) / (h0 + h1) - h0 / (h0 + h1) * d[i - 1]) / p;
	}
	for (i = N - 2; i > 0; i--) m[i] = c[i] * m[i + 1] + d[i];
	r = sqrt(fmax(0, .048 * .048 - (t - .952) * (t - .952)));
	for (i = 1; i < N && t > T[i]; i++) ;
	if (i < N) {
		h = T[i] - T[i - 1];
		a = (T[i] - t) / h;
		b = 1 - a;
		r = fmax(r, a * R[i - 1] + b * R[i] + ((a * a * a - a) * m[i - 1] + (b * b * b - b) * m[i]) * h * h / 6);
	}
	return r * UNIT;
}
static double prof(double t)
{
	double r = -1;
	if (t < 0 || t > NECK + .345 * UNIT) return r;
	if (t < 72) r = 311 - (t < 6 ? 6 - t : 0);
	else if (t < 90) r = 303;
	r = fmax(r, arc(t, 118, 42, 268, 312));
	if (t > 90 && t < 165) r = fmax(r, 224);
	r = fmax(r, arc(t, 198, 37, 219, 234));
	if (t > 233 && t < 860) r = fmax(r, 74 + 158 * pow(fmax(660 - t, 0) / 440, 2.7));
	r = fmax(r, t > 794 ? arc(t, 794, 50, 104, 170) : arc(t, 794, 50, 92, 170));
	if (t > 716 && t < 748) r = fmax(r, 90);
	if (t > 830 && t <= NECK) r = fmax(r, .079 * UNIT);
	r = fmax(r, head(t));
	return r;
}
static int slit(double x, double z)
{
	double t = .655 + (z - NECK) / UNIT, d = t - .755;
	return t > .735 && t < .880 && fabs(x / UNIT - (.012 + d * .62 - d * d * 1.2)) < .0115;
}
static double ridge(double x, int i)
{
	static const double b[] = { -.055, -.13, -.215, -.31, -.42 }, a[] = { .030, .042, .05, .055, .05 }, f[] = { 2.3, 1.75, 1.35, 1.1, .8 };
	double p = i * 2.13 + .6, v = b[i] + a[i] * (sin(x * f[i] * 2 + p) + .45 * sin(x * f[i] * 4.7 + p * 2.2) + .16 * sin(x * f[i] * 11 + p * 3.7));
	if (i == 2) { double k = exp(-pow((x - .43) / .30, 2)); v = v * (1 - k) + (-.165) * k; }
	return v;
}
static col C(double x, double y)
{
	col s0 = hex(dark ? 0x303338 : 0xe2e3e2), s1 = hex(dark ? 0x0f1011 : 0xc3c6c8);
	col c = mix(s0, s1, ss(-.12, .62, y + x * .10));
	double mx = .43, my = .135, R = .205, d = hypot(x - mx, y - my);
	double g = exp(-fmax(d - R, 0) / .16);
	c = add(c, mul(hex(dark ? 0xaeb2b8 : 0xffffff), g * (dark ? .06 : .10)));
	if (d < R) c = mix(c, hex(dark ? 0x8f9398 : 0xfbfbf9), .82 - .25 * ss(R, -R, y - my));
	static const unsigned D[] = { 0x2c2f33, 0x26282b, 0x1e2022, 0x151617, 0x0d0e0f }, W[] = { 0xcdd0d2, 0xb1b5b8, 0x8d9296, 0x666b70, 0x45494d };
	int i;
	for (i = 0; i < 5; i++) {
		if (i == 2) {
			double k = .525 / (NECK + .345 * UNIT), X = (x - .43) / k, Z = (y + .195) / k;
			if (fabs(X) < prof(Z) && !slit(X, Z)) {
				col p = mix(hex(dark ? 0x0c0d0e : 0x4c5156), hex(dark ? 0x1b1d20 : 0x868c90), ss(560, 0, Z) * .8);
				c = p;
			}
		}
		double h = ridge(x, i);
		if (y < h) {
			col b = hex((dark ? D : W)[i]), m = i < 4 ? mix(b, hex(dark ? 0x3a3d42 : 0xeeefee), dark ? .42 : .55) : mul(b, .8);
			c = mix(b, m, ss(0, .20, h - y) * .75);
		}
	}
	return c;
}
int main(int n, char **v)
{
	int w = atoi(v[2]), h = atoi(v[3]), x, y, i, N = n > 4 ? atoi(v[4]) : 5;
	unsigned char *o = malloc(w * h * 3);
	dark = *v[1] == 'd' || *v[1] == 'g';
#pragma omp parallel for private(x, i) schedule(dynamic, 8)
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			col s = { 0, 0, 0 };
			for (i = 0; i < N * N; i++) {
				double u = (i % N + .5) / N + ((i / N + .5) / N - .5) / N, q = (i / N + .5) / N;
				col c = C((x + u - w / 2.) / h, (h / 2. - y - q) / h);
				c.r = cl(c.r); c.g = cl(c.g); c.b = cl(c.b);
				s = add(s, c);
			}
			s = mul(s, 1. / (N * N));
			double d = rnd(x, y, 1) - rnd(x, y, 2), e[3] = { enc(s.r), enc(s.g), enc(s.b) };
			for (i = 0; i < 3; i++) o[(y * w + x) * 3 + i] = (unsigned char)fmin(255, fmax(0, floor(e[i] * 255 + .5 + d)));
		}
	if (*v[1] == 'g' || *v[1] == 'p') {
		unsigned char head[4] = { w & 255, w >> 8, h & 255, h >> 8 };
		fwrite(head, 1, 4, stdout);
		for (i = 0; i < w * h; i++)
			putchar(o[i * 3 + 1]);
		return 0;
	}
	printf("P6\n%d %d\n255\n", w, h);
	fwrite(o, 3, w * h, stdout);
	return 0;
}
