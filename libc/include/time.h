#ifndef _TIME_H
#define _TIME_H

#include <stddef.h>

#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1

typedef long time_t;

struct timespec {
	time_t tv_sec;
	long tv_nsec;
};

struct tm {
	int tm_sec;
	int tm_min;
	int tm_hour;
	int tm_mday;
	int tm_mon;
	int tm_year;
	int tm_wday;
	int tm_yday;
	int tm_isdst;
	long tm_gmtoff;
	const char *tm_zone;
};
int clock_gettime(int, struct timespec *);
int clock_settime(int, const struct timespec *);
time_t time(time_t *);
struct tm *gmtime_r(const time_t *, struct tm *);
struct tm *gmtime(const time_t *);
struct tm *localtime_r(const time_t *, struct tm *);
struct tm *localtime(const time_t *);
time_t timegm(struct tm *);
time_t mktime(struct tm *);
void tzset(void);
extern char *tzname[2];
extern long timezone;
extern int daylight;
size_t strftime(char *, size_t, const char *, const struct tm *);
int nanosleep(const struct timespec *, struct timespec *);

#endif
