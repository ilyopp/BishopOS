#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
static const char *t[] = { "0", "1", "-2.5", "0.1", "3.14159265358979323846", "1e308", "1.7976931348623157e308", "1.7976931348623159e308", "2e308",
 "4.9406564584124654e-324", "2.4703282292062327e-324", "2.4703282292062328e-324", "1e-400", "2.2250738585072011e-308", "2.2250738585072014e-308",
 "123456789012345678901234567890", "0x1.8p3", "0x.1p-2", "  +.5e1x", "inf", "-Infinity", "nan", ".", "1e", "0.000000000000000000000000000000000000001",
 "9007199254740993", "9007199254740995", "1.00000000000000011102230246251565404236316680908203125", "1.00000000000000011102230246251565404236316680908203126",
 "3.4028235e38", "1e39", "1.4e-45", "7e-46", "0x1p-1074", "0x1.fffffffffffff8p1023", "6.5536e4", "1e23", "8.589973e9", 0 };
int main(void)
{
	int i;
	for (i = 0; t[i]; i++) {
		char *e;
		double d;
		float f;
		long double l;
		unsigned long long u;
		errno = 0;
		d = strtod(t[i], &e);
		u = 0;
		memcpy(&u, &d, 8);
		printf("%-58s d=%016llx end=%ld e=%d", t[i], u, (long)(e - t[i]), errno ? 1 : 0);
		f = strtof(t[i], NULL);
		memcpy(&u, &f, 4);
		u &= 0xffffffff;
		printf(" f=%08llx", u);
		l = strtold(t[i], NULL);
		u = 0;
		memcpy(&u, &l, 8);
		printf(" l=%016llx", u);
		u = 0;
		memcpy(&u, (char *)&l + 8, 2);
		printf(":%04llx\n", u);
	}
	return 0;
}
