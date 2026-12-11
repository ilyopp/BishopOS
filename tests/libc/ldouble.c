#include <stdio.h>

static void show(long double a, long double b, long double c)
{
	printf("%Lg %Lg %Lg\n", a, b, c);
}

static long double sum(long double a, long double b)
{
	return a + b;
}

int main(void)
{
	double x = -0.3, y = 1, z = 2.5;
	float f = 0.25f, g = -4;
	show(y, x, z);
	show(f, g, x);
	printf("%Lg %Lg\n", sum(y, x), sum(f, z));
	return 0;
}
