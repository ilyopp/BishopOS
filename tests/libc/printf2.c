#include <stdio.h>
int main(void)
{
	double v[] = { 0, -0.0, 1, 1.5, -2.5, 0.1, 255.75, 1e300, 5e-324, 2.2250738585072014e-308, 1.0 / 0.0 };
	const char *fm[] = { "[%a]", "[%A]", "[%.0a]", "[%.1a]", "[%.3a]", "[%.20a]", "[%#.0a]", "[%+15a]", "[%-15a|]", "[%015a]", 0 };
	int i, j;
	for (j = 0; fm[j]; j++) {
		for (i = 0; i < 11; i++)
			printf(fm[j], v[i]);
		printf("\n");
	}
	printf("[%#.0o][%#.o][%#8.0o][%#o][%#.3o][%+p][% p][%p][%10p]\n", 0, 0, 0, 0, 8, (void *)0x1234, (void *)0x10, (void *)0, (void *)0);
	return 0;
}
