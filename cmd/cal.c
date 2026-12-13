#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *months[] = { "January", "February", "March",	    "April",   "May",	   "June",
				"July",	   "August",   "September", "October", "November", "December" };

static int leap(int y)
{
	return (y % 4 == 0 && y % 100) || y % 400 == 0;
}

static int days(int m, int y)
{
	static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return m == 1 && leap(y) ? 29 : d[m];
}

static int weekday(int d, int m, int y)
{
	static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	if (m < 2)
		y--;
	return (y + y / 4 - y / 100 + y / 400 + t[m] + d) % 7;
}

static void month_lines(int m, int y, char lines[8][32], int with_year)
{
	char title[40];
	int i, first = weekday(1, m, y), n = days(m, y), line = 2, col = 0;
	if (with_year)
		snprintf(title, sizeof title, "%s %d", months[m], y);
	else
		snprintf(title, sizeof title, "%s", months[m]);
	for (i = 0; i < 8; i++)
		memset(lines[i], ' ', 20), lines[i][20] = 0;
	i = (int)(21 - strlen(title)) / 2;
	memcpy(lines[0] + i, title, strlen(title));
	memcpy(lines[1], "Su Mo Tu We Th Fr Sa", 20);
	for (col = first, i = 1; i <= n; i++) {
		char d[4];
		snprintf(d, sizeof d, "%2d", i);
		memcpy(lines[line] + col * 3, d, 2);
		if (++col == 7) {
			col = 0;
			line++;
		}
	}
}

int main(int argc, char **argv)
{
	time_t now = time(NULL);
	struct tm tm;
	int m, y, i, k, r;
	char lines[3][8][32];
	localtime_r(&now, &tm);
	m = tm.tm_mon;
	y = tm.tm_year + 1900;
	if (argc == 2) {
		y = atoi(argv[1]);
		if (y < 1 || y > 9999)
			goto usage;
		{
			char ys[8];
			int l = snprintf(ys, sizeof ys, "%d", y);
			printf("%*s%s%*s\n\n", (66 - l) / 2, "", ys, 66 - l - (66 - l) / 2, "");
		}
		for (r = 0; r < 4; r++) {
			for (k = 0; k < 3; k++)
				month_lines(r * 3 + k, y, lines[k], 0);
			for (i = 0; i < 8; i++)
				printf("%s   %s   %s\n", lines[0][i], lines[1][i], lines[2][i]);
		}
		return 0;
	}
	if (argc == 3) {
		m = atoi(argv[1]) - 1;
		y = atoi(argv[2]);
		if (m < 0 || m > 11 || y < 1 || y > 9999)
			goto usage;
	} else if (argc != 1)
		goto usage;
	month_lines(m, y, lines[0], 1);
	for (i = 0; i < 8; i++)
		printf("%s\n", lines[0][i]);
	return 0;
usage:
	fprintf(stderr, "usage: cal [[MONTH] YEAR]\n");
	return 1;
}
