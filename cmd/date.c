#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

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

static int parse(const char *s, time_t *t)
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

int main(int argc, char **argv)
{
	struct timespec ts;
	struct stat st;
	struct tm tm;
	const char *fmt = "%a %b %e %H:%M:%S %Z %Y", *set = NULL;
	char out[4096];
	time_t t;
	int i;
	clock_gettime(CLOCK_REALTIME, &ts);
	t = ts.tv_sec;
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '+') {
			fmt = a + 1;
		} else if (!strcmp(a, "-u") || !strcmp(a, "--utc")) {
			setenv("TZ", "UTC0", 1);
		} else if (!strcmp(a, "-R")) {
			fmt = "%a, %d %b %Y %H:%M:%S %z";
		} else if (!strcmp(a, "-I") || !strcmp(a, "-Idate")) {
			fmt = "%Y-%m-%d";
		} else if (!strcmp(a, "-Ihours")) {
			fmt = "%Y-%m-%dT%H%:z";
		} else if (!strcmp(a, "-Iminutes")) {
			fmt = "%Y-%m-%dT%H:%M%:z";
		} else if (!strcmp(a, "-Iseconds")) {
			fmt = "%Y-%m-%dT%H:%M:%S%:z";
		} else if (!strcmp(a, "-d") || !strncmp(a, "-d", 2) || !strncmp(a, "--date=", 7)) {
			const char *v = !strncmp(a, "--date=", 7) ? a + 7 : a[2] ? a + 2 : argv[++i];
			if (!v) {
				dprintf(2, "date: option requires an argument -- 'd'\nTry 'date --help' for more information.\n");
				return 1;
			}
			if (parse(v, &t) < 0) {
				dprintf(2, "date: invalid date '%s'\n", v);
				return 1;
			}
		} else if (!strcmp(a, "-r") || !strcmp(a, "-s")) {
			const char *v = argv[++i];
			if (!v) {
				dprintf(2, "date: option requires an argument -- '%c'\nTry 'date --help' for more information.\n", a[1]);
				return 1;
			}
			if (a[1] == 's') {
				set = v;
			} else if (stat(v, &st) < 0) {
				dprintf(2, "date: %s: %s\n", v, strerror(errno));
				return 1;
			} else {
				t = st.st_mtime;
			}
		} else {
			dprintf(2, a[0] == '-' ? "date: invalid option -- '%s'\nTry 'date --help' for more information.\n" :
				"date: invalid date '%s'\n", a[0] == '-' ? a + 1 : a);
			return 1;
		}
	}
	if (set) {
		if (parse(set, &t) < 0) {
			dprintf(2, "date: invalid date '%s'\n", set);
			return 1;
		}
		ts.tv_sec = t;
		ts.tv_nsec = 0;
		if (clock_settime(CLOCK_REALTIME, &ts) < 0) {
			dprintf(2, "date: cannot set date: %s\n", strerror(errno));
			return 1;
		}
	}
	localtime_r(&t, &tm);
	strftime(out, sizeof out, fmt, &tm);
	printf("%s\n", out);
	return 0;
}
