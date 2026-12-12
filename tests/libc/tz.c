#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static void show(const char *tz)
{
	static const long long ts[] = { 0, 1700000000, 1711846799, 1711846800, 1729990799, 1729990800, 1743296400, 4102444800LL, 4118000000LL, 1600000000 };
	char b[100];
	setenv("TZ", tz, 1);
	tzset();
	printf("%s\n", tz);
	for (unsigned i = 0; i < sizeof ts / sizeof *ts; i++) {
		time_t t = ts[i];
		struct tm tm;
		localtime_r(&t, &tm);
		strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S %Z %z %:z", &tm);
		printf(" %s %d %s\n", b, tm.tm_isdst, mktime(&tm) == t ? "ok" : "MKTIME");
	}
}
int main(void)
{
	static const char *z[] = { "CET-1CEST,M3.5.0,M10.5.0/3", "<-03>3", "EST5EDT,M3.2.0,M11.1.0", "AEST-10AEDT,M10.1.0,M4.1.0/3", "IST-5:30", "UTC0", "UTC", NULL };
	for (int i = 0; z[i]; i++)
		show(z[i]);
	return 0;
}
