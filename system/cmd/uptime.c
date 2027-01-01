#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char buf[256];
	double up = 0, l1 = 0, l5 = 0, l15 = 0;
	FILE *f = fopen("/proc/uptime", "r");
	time_t now = time(NULL);
	struct tm tm;
	long s;
	if (!f || !fgets(buf, sizeof buf, f)) {
		perror("uptime: /proc/uptime");
		return 1;
	}
	fclose(f);
	up = strtod(buf, NULL);
	if ((f = fopen("/proc/loadavg", "r")) && fgets(buf, sizeof buf, f)) {
		char *p = buf;
		l1 = strtod(p, &p);
		l5 = strtod(p, &p);
		l15 = strtod(p, &p);
	}
	if (f)
		fclose(f);
	s = (long)up;
	if (argc > 1 && argv[1][0] == '-' && argv[1][1] == 'p') {
		long part[3] = { s / 86400, s % 86400 / 3600, s % 3600 / 60 };
		const char *unit[3] = { "day", "hour", "minute" };
		int i, any = 0;
		printf("up");
		for (i = 0; i < 3; i++)
			if (part[i] || (i == 2 && !any)) {
				printf("%s %ld %s%s", any ? "," : "", part[i], unit[i], part[i] == 1 ? "" : "s");
				any = 1;
			}
		putchar('\n');
		return 0;
	}
	localtime_r(&now, &tm);
	printf(" %02d:%02d:%02d up ", tm.tm_hour, tm.tm_min, tm.tm_sec);
	if (s >= 86400)
		printf("%ld day%s, ", s / 86400, s >= 172800 ? "s" : "");
	if (s % 86400 >= 3600)
		printf("%2ld:%02ld, ", s % 86400 / 3600, s % 3600 / 60);
	else
		printf("%ld min, ", s % 3600 / 60);
	printf(" load average: %.2f, %.2f, %.2f\n", l1, l5, l15);
	return 0;
}
