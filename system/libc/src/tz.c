#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAXT 2400
#define MAXTYPE 64

struct rule {
	char kind;
	int m, w, d;
	long time;
};

static int64_t when[MAXT];
static unsigned char which[MAXT];
static long off[MAXTYPE];
static unsigned char dst[MAXTYPE], abbr_at[MAXTYPE];
static char abbr[256];
static int nt, ntype;
static char std_name[16] = "UTC", dst_name[16];
static long std_off, dst_off;
static int has_rule, has_dst;
static struct rule rstart, rend;
static char loaded[256];
static int ready;

char *tzname[2] = { std_name, dst_name };
long timezone;
int daylight;

static int64_t be(const unsigned char *p, int n)
{
	int64_t v = (signed char)p[0];
	int i;
	for (i = 1; i < n; i++)
		v = v << 8 | p[i];
	return v;
}

static const char *name(const char *s, char *out)
{
	size_t n = 0;
	if (*s == '<') {
		for (s++; *s && *s != '>'; s++)
			if (n < 15)
				out[n++] = *s;
		if (*s != '>')
			return NULL;
		s++;
	} else
		for (; (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'); s++)
			if (n < 15)
				out[n++] = *s;
	out[n] = 0;
	return n >= 3 ? s : NULL;
}

static const char *hms(const char *s, long *v)
{
	long sign = 1, h = 0, m = 0, x = 0;
	if (*s == '+' || *s == '-')
		sign = *s++ == '-' ? -1 : 1;
	if (*s < '0' || *s > '9')
		return NULL;
	while (*s >= '0' && *s <= '9')
		h = h * 10 + *s++ - '0';
	if (*s == ':') {
		for (s++; *s >= '0' && *s <= '9';)
			m = m * 10 + *s++ - '0';
		if (*s == ':')
			for (s++; *s >= '0' && *s <= '9';)
				x = x * 10 + *s++ - '0';
	}
	if (h > 167 || m > 59 || x > 59)
		return NULL;
	*v = sign * (h * 3600 + m * 60 + x);
	return s;
}

static const char *date_rule(const char *s, struct rule *r)
{
	char *e;
	r->time = 7200;
	if (*s == 'M') {
		r->kind = 'M';
		r->m = strtol(s + 1, &e, 10);
		if (*e != '.')
			return NULL;
		r->w = strtol(e + 1, &e, 10);
		if (*e != '.')
			return NULL;
		r->d = strtol(e + 1, &e, 10);
		if (r->m < 1 || r->m > 12 || r->w < 1 || r->w > 5 || r->d < 0 || r->d > 6)
			return NULL;
	} else {
		r->kind = *s == 'J' ? 'J' : 'n';
		r->d = strtol(s + (*s == 'J'), &e, 10);
		if (e == s + (*s == 'J'))
			return NULL;
	}
	s = e;
	if (*s == '/' && !(s = hms(s + 1, &r->time)))
		return NULL;
	return s;
}

static int posix(const char *s)
{
	long v;
	if (!(s = name(s, std_name)) || !(s = hms(s, &v)))
		return -1;
	std_off = -v;
	has_rule = has_dst = 0;
	if (!*s)
		return 0;
	if (!(s = name(s, dst_name)))
		return -1;
	has_dst = 1;
	dst_off = std_off + 3600;
	if (*s && *s != ',') {
		if (!(s = hms(s, &v)))
			return -1;
		dst_off = -v;
	}
	if (*s != ',')
		return *s ? -1 : 0;
	if (!(s = date_rule(s + 1, &rstart)) || *s != ',' || !(s = date_rule(s + 1, &rend)) || *s)
		return -1;
	has_rule = 1;
	return 0;
}

static int load(const char *path)
{
	static unsigned char buf[65536];
	unsigned char *p, *e;
	long n = 0, r;
	int fd = open(path, O_RDONLY | O_CLOEXEC), v2, tsz, i;
	int64_t cnt[6];
	if (fd < 0)
		return -1;
	while (n < (long)sizeof buf && (r = read(fd, buf + n, sizeof buf - n)) > 0)
		n += r;
	close(fd);
	if (n < 44 || memcmp(buf, "TZif", 4))
		return -1;
	p = buf;
	e = buf + n;
	v2 = buf[4] >= '2';
	for (;;) {
		for (i = 0; i < 6; i++)
			if ((cnt[i] = be(p + 20 + 4 * i, 4)) < 0)
				return -1;
		tsz = p == buf ? 4 : 8;
		{
			long len = cnt[3] * tsz + cnt[3] + cnt[4] * 6 + cnt[5] + cnt[2] * (tsz + 4) + cnt[1] + cnt[0];
			if (cnt[3] < 0 || cnt[4] < 1 || cnt[4] > MAXTYPE || cnt[5] > 255 || cnt[3] > MAXT || len > e - p - 44)
				return -1;
			if (v2 && p == buf) {
				p += 44 + len;
				if (e - p < 44 || memcmp(p, "TZif", 4))
					return -1;
				continue;
			}
		}
		break;
	}
	p += 44;
	nt = cnt[3];
	ntype = cnt[4];
	for (i = 0; i < nt; i++, p += tsz)
		when[i] = be(p, tsz);
	for (i = 0; i < nt; i++) {
		which[i] = *p++;
		if (which[i] >= ntype)
			return -1;
	}
	for (i = 0; i < ntype; i++, p += 6) {
		off[i] = be(p, 4);
		dst[i] = p[4];
		abbr_at[i] = p[5] < cnt[5] ? p[5] : 0;
	}
	memset(abbr, 0, sizeof abbr);
	memcpy(abbr, p, cnt[5]);
	p += cnt[5] + cnt[2] * (tsz + 4) + cnt[1] + cnt[0];
	has_rule = 0;
	if (v2 && p < e && *p == '\n') {
		char foot[128];
		unsigned char *q = memchr(p + 1, '\n', e - p - 1);
		if (q && q - p - 1 < (long)sizeof foot && q > p + 1) {
			memcpy(foot, p + 1, q - p - 1);
			foot[q - p - 1] = 0;
			if (posix(foot) < 0)
				has_rule = 0;
		}
	}
	for (i = 0; i < ntype && dst[i]; i++)
		;
	if (i < ntype && !has_rule) {
		std_off = off[i];
		strncpy(std_name, abbr + abbr_at[i], 15);
	}
	return 0;
}

void tzset(void)
{
	const char *tz = getenv("TZ");
	char path[300];
	if (!tz)
		tz = "/etc/localtime";
	if (*tz == ':')
		tz++;
	if (ready && !strncmp(loaded, tz, sizeof loaded - 1))
		return;
	ready = 1;
	strncpy(loaded, tz, sizeof loaded - 1);
	nt = ntype = 0;
	has_rule = has_dst = 0;
	std_off = dst_off = 0;
	strcpy(std_name, "UTC");
	dst_name[0] = 0;
	if (*tz == '/')
		snprintf(path, sizeof path, "%s", tz);
	else if (*tz && !strstr(tz, ".."))
		snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", tz);
	else
		path[0] = 0;
	if (!*path || load(path) < 0) {
		nt = ntype = 0;
		if (!*tz || *tz == '/' || posix(tz) < 0) {
			has_rule = has_dst = 0;
			std_off = 0;
			strcpy(std_name, "UTC");
		}
	}
	timezone = -std_off;
	daylight = has_dst;
}

static long days_civil(long y, int m, int d)
{
	long era, yoe, doy;
	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int64_t rule_at(const struct rule *r, long y, long local_off)
{
	static const int mlen[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int leap = (y % 4 == 0 && y % 100) || y % 400 == 0;
	long day;
	if (r->kind == 'M') {
		long first = days_civil(y, r->m, 1);
		int wd = (int)(((first + 4) % 7 + 7) % 7), len = mlen[r->m - 1] + (r->m == 2 && leap);
		int md = 1 + (r->d - wd + 7) % 7 + 7 * (r->w - 1);
		while (md > len)
			md -= 7;
		day = first + md - 1;
	} else if (r->kind == 'J')
		day = days_civil(y, 1, 1) + r->d - 1 + (leap && r->d >= 60);
	else
		day = days_civil(y, 1, 1) + r->d;
	return (int64_t)day * 86400 + r->time - local_off;
}

static int by_rule(time_t t, long *o, const char **z)
{
	struct tm g;
	time_t lt = t + std_off;
	int64_t a, b;
	int in;
	*o = std_off;
	*z = std_name;
	if (!has_dst || !has_rule)
		return 0;
	gmtime_r(&lt, &g);
	a = rule_at(&rstart, g.tm_year + 1900L, std_off);
	b = rule_at(&rend, g.tm_year + 1900L, dst_off);
	in = a < b ? t >= a && t < b : !(t >= b && t < a);
	if (in) {
		*o = dst_off;
		*z = dst_name;
	}
	return in;
}

struct tm *localtime_r(const time_t *t, struct tm *tm)
{
	long o = 0;
	const char *z = "UTC";
	int isdst = 0;
	time_t lt;
	tzset();
	if (nt && *t >= when[0] && !(has_rule && *t >= when[nt - 1])) {
		int lo = 0, hi = nt - 1;
		while (lo < hi) {
			int mid = (lo + hi + 1) / 2;
			if (when[mid] <= *t)
				lo = mid;
			else
				hi = mid - 1;
		}
		o = off[which[lo]];
		isdst = dst[which[lo]];
		z = abbr + abbr_at[which[lo]];
	} else if ((nt && *t < when[0]) || (ntype && !has_rule && !nt)) {
		int i;
		for (i = 0; i < ntype && dst[i]; i++)
			;
		if (i == ntype)
			i = 0;
		o = off[i];
		z = abbr + abbr_at[i];
	} else if (nt && !has_rule) {
		o = off[which[nt - 1]];
		isdst = dst[which[nt - 1]];
		z = abbr + abbr_at[which[nt - 1]];
	} else
		isdst = by_rule(*t, &o, &z);
	lt = *t + o;
	gmtime_r(&lt, tm);
	tm->tm_isdst = isdst;
	tm->tm_gmtoff = o;
	tm->tm_zone = z;
	return tm;
}

struct tm *localtime(const time_t *t)
{
	static struct tm tm;
	return localtime_r(t, &tm);
}

time_t mktime(struct tm *tm)
{
	struct tm c = *tm, l;
	time_t g = timegm(&c), t = g;
	int i;
	for (i = 0; i < 3; i++) {
		localtime_r(&t, &l);
		if (t == g - l.tm_gmtoff)
			break;
		t = g - l.tm_gmtoff;
	}
	if (tm->tm_isdst >= 0 && l.tm_isdst != (tm->tm_isdst > 0)) {
		time_t u = t + (l.tm_isdst ? 3600 : -3600);
		struct tm k;
		localtime_r(&u, &k);
		if (k.tm_isdst == (tm->tm_isdst > 0) && u + k.tm_gmtoff == g)
			t = u;
	}
	localtime_r(&t, tm);
	return t;
}
