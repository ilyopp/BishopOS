#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "syscall.h"

int clock_gettime(int clock, struct timespec *ts)
{
	return syscall2(SYS_clock_gettime, clock, ts);
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
	return syscall2(SYS_nanosleep, req, rem);
}

time_t time(time_t *t)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	if (t)
		*t = ts.tv_sec;
	return ts.tv_sec;
}

static long days_from_civil(long y, int m, int d)
{
	long era, yoe, doy, doe;
	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

struct tm *gmtime_r(const time_t *t, struct tm *tm)
{
	long days = *t / 86400, secs = *t % 86400, era, doe, yoe, y, doy, mp;
	if (secs < 0) {
		secs += 86400;
		days--;
	}
	tm->tm_hour = secs / 3600;
	tm->tm_min = secs / 60 % 60;
	tm->tm_sec = secs % 60;
	tm->tm_wday = (int)(((days + 4) % 7 + 7) % 7);
	days += 719468;
	era = (days >= 0 ? days : days - 146096) / 146097;
	doe = days - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	tm->tm_mday = doy - (153 * mp + 2) / 5 + 1;
	tm->tm_mon = mp < 10 ? mp + 2 : mp - 10;
	y += tm->tm_mon <= 1;
	tm->tm_year = y - 1900;
	tm->tm_yday = days_from_civil(y, tm->tm_mon + 1, tm->tm_mday) - days_from_civil(y, 1, 1);
	tm->tm_isdst = 0;
	tm->tm_gmtoff = 0;
	tm->tm_zone = "UTC";
	return tm;
}

struct tm *gmtime(const time_t *t)
{
	static struct tm tm;
	return gmtime_r(t, &tm);
}

time_t timegm(struct tm *tm)
{
	long y = tm->tm_year + 1900L, m = tm->tm_mon;
	time_t t;
	y += m / 12;
	m %= 12;
	if (m < 0) {
		m += 12;
		y--;
	}
	t = days_from_civil(y, m + 1, 1) + tm->tm_mday - 1;
	t = t * 86400 + tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec;
	gmtime_r(&t, tm);
	return t;
}

static const char *const wday[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const mon[] = { "January", "February", "March", "April", "May", "June", "July",
	"August", "September", "October", "November", "December" };

struct sink {
	char *s;
	size_t cap, n;
};

static void put(struct sink *k, const char *s, size_t len)
{
	while (len--) {
		if (k->n + 1 < k->cap)
			k->s[k->n] = *s;
		k->n++;
		s++;
	}
}

static void num(struct sink *k, long v, int width, char pad)
{
	char buf[24], *p = buf + sizeof buf;
	int neg = v < 0, len;
	unsigned long u = neg ? -(unsigned long)v : (unsigned long)v;
	do
		*--p = '0' + u % 10;
	while (u /= 10);
	len = buf + sizeof buf - p;
	if (neg)
		width--;
	if (neg && pad == '0')
		put(k, "-", 1);
	for (; pad && len < width; width--)
		put(k, &pad, 1);
	if (neg && pad != '0')
		put(k, "-", 1);
	put(k, p, buf + sizeof buf - p);
}

static void fmt(struct sink *k, const char *f, const struct tm *tm)
{
	char pad, c;
	int hour12, iso_year, iso_week, wd, yd;
	time_t t;
	for (; *f; f++) {
		if (*f != '%') {
			put(k, f, 1);
			continue;
		}
		pad = 0;
		if (f[1] == '-' || f[1] == '_' || f[1] == '0') {
			pad = f[1] == '-' ? 1 : f[1] == '_' ? ' ' : '0';
			f++;
		}
		c = *++f;
		if (!c)
			break;
#define P(d) (pad == 1 ? 0 : pad ? pad : (d))
		switch (c) {
		case 'a': put(k, wday[tm->tm_wday], 3); break;
		case 'A': put(k, wday[tm->tm_wday], strlen(wday[tm->tm_wday])); break;
		case 'b': case 'h': put(k, mon[tm->tm_mon], 3); break;
		case 'B': put(k, mon[tm->tm_mon], strlen(mon[tm->tm_mon])); break;
		case 'c': fmt(k, "%a %b %e %H:%M:%S %Y", tm); break;
		case 'C': num(k, (tm->tm_year + 1900) / 100, 2, P('0')); break;
		case 'd': num(k, tm->tm_mday, 2, P('0')); break;
		case 'D': fmt(k, "%m/%d/%y", tm); break;
		case 'e': num(k, tm->tm_mday, 2, P(' ')); break;
		case 'F': fmt(k, "%Y-%m-%d", tm); break;
		case 'H': num(k, tm->tm_hour, 2, P('0')); break;
		case 'k': num(k, tm->tm_hour, 2, P(' ')); break;
		case 'I': case 'l':
			hour12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
			num(k, hour12, 2, P(c == 'I' ? '0' : ' '));
			break;
		case 'j': num(k, tm->tm_yday + 1, 3, P('0')); break;
		case 'm': num(k, tm->tm_mon + 1, 2, P('0')); break;
		case 'M': num(k, tm->tm_min, 2, P('0')); break;
		case 'n': put(k, "\n", 1); break;
		case 't': put(k, "\t", 1); break;
		case 'p': put(k, tm->tm_hour < 12 ? "AM" : "PM", 2); break;
		case 'P': put(k, tm->tm_hour < 12 ? "am" : "pm", 2); break;
		case 'r': fmt(k, "%I:%M:%S %p", tm); break;
		case 'R': fmt(k, "%H:%M", tm); break;
		case 's': {
			struct tm copy = *tm;
			t = timegm(&copy) - tm->tm_gmtoff;
			num(k, t, 1, 0);
			break;
		}
		case 'S': num(k, tm->tm_sec, 2, P('0')); break;
		case 'T': fmt(k, "%H:%M:%S", tm); break;
		case 'u': num(k, tm->tm_wday ? tm->tm_wday : 7, 1, 0); break;
		case 'w': num(k, tm->tm_wday, 1, 0); break;
		case 'x': fmt(k, "%m/%d/%y", tm); break;
		case 'X': fmt(k, "%H:%M:%S", tm); break;
		case 'y': num(k, (tm->tm_year + 1900) % 100, 2, P('0')); break;
		case 'Y': num(k, tm->tm_year + 1900L, 1, pad == 1 ? 0 : pad); break;
		case 'U': num(k, (tm->tm_yday + 7 - tm->tm_wday) / 7, 2, P('0')); break;
		case 'W': num(k, (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7, 2, P('0')); break;
		case 'G': case 'g': case 'V':
			wd = (tm->tm_wday + 6) % 7;
			yd = tm->tm_yday;
			iso_year = tm->tm_year + 1900;
			iso_week = (yd - wd + 10) / 7;
			if (iso_week < 1) {
				int py = iso_year - 1;
				int pdays = 365 + ((py % 4 == 0 && py % 100) || py % 400 == 0);
				iso_year = py;
				iso_week = (yd + pdays - wd + 10) / 7;
			} else {
				int days = 365 + ((iso_year % 4 == 0 && iso_year % 100) || iso_year % 400 == 0);
				if (yd - wd + 3 >= days) {
					iso_week = 1;
					iso_year++;
				}
			}
			if (c == 'V')
				num(k, iso_week, 2, P('0'));
			else if (c == 'G')
				num(k, iso_year, 1, 0);
			else
				num(k, iso_year % 100, 2, P('0'));
			break;
		case 'z':
		case ':': {
			long o = tm->tm_gmtoff < 0 ? -tm->tm_gmtoff : tm->tm_gmtoff;
			char z[8];
			if (c == ':' && f[1] != 'z') {
				put(k, f - 1, 2);
				break;
			}
			if (c == ':')
				f++;
			z[0] = tm->tm_gmtoff < 0 ? '-' : '+';
			z[1] = '0' + o / 36000;
			z[2] = '0' + o / 3600 % 10;
			z[3] = ':';
			z[4] = '0' + o / 600 % 6;
			z[5] = '0' + o / 60 % 10;
			if (c == ':')
				put(k, z, 6);
			else {
				put(k, z, 3);
				put(k, z + 4, 2);
			}
			break;
		}
		case 'Z': put(k, tm->tm_zone ? tm->tm_zone : "UTC", strlen(tm->tm_zone ? tm->tm_zone : "UTC")); break;
		case '%': put(k, "%", 1); break;
		default:
			put(k, f - 1, 2);
		}
#undef P
	}
}

size_t strftime(char *s, size_t max, const char *f, const struct tm *tm)
{
	struct sink k = { s, max, 0 };
	fmt(&k, f, tm);
	if (k.n >= max) {
		if (max)
			s[0] = 0;
		return 0;
	}
	s[k.n] = 0;
	return k.n;
}

int clock_settime(int clock, const struct timespec *ts)
{
	return syscall2(SYS_clock_settime, clock, ts);
}

int gettimeofday(struct timeval *tv, void *tz)
{
	struct timespec ts;
	(void)tz;
	if (clock_gettime(CLOCK_REALTIME, &ts) < 0)
		return -1;
	if (tv) {
		tv->tv_sec = ts.tv_sec;
		tv->tv_usec = ts.tv_nsec / 1000;
	}
	return 0;
}

unsigned sleep(unsigned secs)
{
	struct timespec t = { secs, 0 };
	if (nanosleep(&t, &t) < 0)
		return t.tv_sec + (t.tv_nsec > 0);
	return 0;
}
