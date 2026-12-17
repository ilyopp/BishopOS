#include <date.h>
#include <stdlib.h>
#include <string.h>

static int digits(const char **p, int n, int *out)
{
	int v = 0, i;
	for (i = 0; i < n; i++) {
		if ((*p)[i] < '0' || (*p)[i] > '9')
			return -1;
		v = v * 10 + (*p)[i] - '0';
	}
	*p += n;
	*out = v;
	return 0;
}

int date_parse(const char *s, time_t *t)
{
	struct tm tm;
	const char *p = s;
	char *end;
	int y, mo, d, h = 0, mi = 0, sec = 0, utc = 0;
	while (*p == ' ')
		p++;
	if (*p == '@') {
		*t = strtol(p + 1, &end, 10);
		return end == p + 1 || *end ? -1 : 0;
	}
	if (!strcmp(p, "now") || !*p)
		return 0;
	if (digits(&p, 4, &y) || *p++ != '-' || digits(&p, 2, &mo) || *p++ != '-' || digits(&p, 2, &d))
		return -1;
	if (*p == ' ' || *p == 'T') {
		p++;
		if (digits(&p, 2, &h) || *p++ != ':' || digits(&p, 2, &mi))
			return -1;
		if (*p == ':' && (p++, digits(&p, 2, &sec)))
			return -1;
	}
	while (*p == ' ')
		p++;
	if (*p == 'Z' || !strcmp(p, "UTC")) {
		p += strlen(p);
		utc = 1;
	}
	if (*p || mo < 1 || mo > 12 || d < 1 || h > 23 || mi > 59 || sec > 60)
		return -1;
	{
		static const int mdays[] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
		int leap = (y % 4 == 0 && y % 100) || y % 400 == 0;
		if (d > mdays[mo - 1] || (mo == 2 && d == 29 && !leap))
			return -1;
	}
	memset(&tm, 0, sizeof tm);
	tm.tm_year = y - 1900;
	tm.tm_mon = mo - 1;
	tm.tm_mday = d;
	tm.tm_hour = h;
	tm.tm_min = mi;
	tm.tm_sec = sec;
	tm.tm_isdst = -1;
	*t = utc ? timegm(&tm) : mktime(&tm);
	return 0;
}
