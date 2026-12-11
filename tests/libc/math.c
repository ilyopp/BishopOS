#include <stdio.h>
#include <math.h>
int main(void)
{
	double v[] = { 0, -0.0, 1e-300, 1e-10, 0.5, -0.7, 1, M_PI_4, M_PI_2, M_PI, 2, 3, -3.5, 10, 100, 1e5, 1e10, -1e15, 1e20, 1e22, 1e100, 1e300, 1.7e308, 6381956970095103.0 * 1048576.0 };
	int i;
	for (i = 0; i < (int)(sizeof v / sizeof *v); i++)
		printf("%-12g sin=%.15g cos=%.15g tan=%.15g\n", v[i], sin(v[i]), cos(v[i]), tan(v[i]));
	for (i = 0; i < 12; i++)
		printf("%-12g sinh=%.15g cosh=%.15g tanh=%.15g exp=%.15g log=%.15g atan=%.15g\n", v[i], sinh(v[i]), cosh(v[i]), tanh(v[i]), exp(v[i]), log(fabs(v[i]) + 1), atan(v[i]));
	printf("%g %g %g %g\n", hypot(0, 1e200), hypot(0, 1e-200), hypot(1e200, 1e200), hypot(3, 4));
	printf("%g %g %g %g %g %g %g\n", pow(-0.0, -3), pow(-1, INFINITY), pow(-1, -INFINITY), pow(-2, 3), pow(2, 0.5), pow(-8, 1.0 / 3), pow(10, 308));
	printf("%.15g %.15g %.15g %.15g\n", asin(0.5), acos(-0.3), atan2(-1, -1), log10(1000));
	return 0;
}
