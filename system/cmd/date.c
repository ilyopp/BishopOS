#include <date.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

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
			if (date_parse(v, &t) < 0) {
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
		if (date_parse(set, &t) < 0) {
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
