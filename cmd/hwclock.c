#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define RTC_RD_TIME  0x80247009
#define RTC_SET_TIME 0x4024700a

struct rtc_time {
	int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
};

static time_t from_utc(struct tm *tm)
{
	long long y = tm->tm_year + 1900, m = tm->tm_mon + 1, d = tm->tm_mday;
	if (m <= 2) {
		y--;
		m += 12;
	}
	return (time_t)(((365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 719469) * 86400) +
			tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/rtc0";
	int i, mode = 'r', local = 0, fd;
	struct rtc_time rt;
	struct tm tm;
	time_t t;
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "-r") || !strcmp(a, "--show"))
			mode = 'r';
		else if (!strcmp(a, "-s") || !strcmp(a, "--hctosys"))
			mode = 's';
		else if (!strcmp(a, "-w") || !strcmp(a, "--systohc"))
			mode = 'w';
		else if (!strcmp(a, "-u") || !strcmp(a, "--utc"))
			local = 0;
		else if (!strcmp(a, "-l") || !strcmp(a, "--localtime"))
			local = 1;
		else if ((!strcmp(a, "-f") || !strcmp(a, "--rtc")) && i + 1 < argc)
			dev = argv[++i];
		else {
			fprintf(stderr, "usage: hwclock [-r|-s|-w] [-u|-l] [-f DEVICE]\n");
			return 1;
		}
	}
	if ((fd = open(dev, mode == 'w' ? O_WRONLY | O_CLOEXEC : O_RDONLY | O_CLOEXEC)) < 0 &&
	    (strcmp(dev, "/dev/rtc0") || (fd = open("/dev/rtc", mode == 'w' ? O_WRONLY | O_CLOEXEC : O_RDONLY | O_CLOEXEC)) < 0)) {
		fprintf(stderr, "hwclock: %s: %s\n", dev, strerror(errno));
		return 1;
	}
	if (mode == 'w') {
		t = time(NULL);
		if (local)
			localtime_r(&t, &tm);
		else
			gmtime_r(&t, &tm);
		memset(&rt, 0, sizeof rt);
		rt.tm_sec = tm.tm_sec;
		rt.tm_min = tm.tm_min;
		rt.tm_hour = tm.tm_hour;
		rt.tm_mday = tm.tm_mday;
		rt.tm_mon = tm.tm_mon;
		rt.tm_year = tm.tm_year;
		if (ioctl(fd, RTC_SET_TIME, &rt) < 0) {
			fprintf(stderr, "hwclock: cannot set the RTC: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	if (ioctl(fd, RTC_RD_TIME, &rt) < 0) {
		fprintf(stderr, "hwclock: cannot read the RTC: %s\n", strerror(errno));
		return 1;
	}
	close(fd);
	memset(&tm, 0, sizeof tm);
	tm.tm_sec = rt.tm_sec;
	tm.tm_min = rt.tm_min;
	tm.tm_hour = rt.tm_hour;
	tm.tm_mday = rt.tm_mday;
	tm.tm_mon = rt.tm_mon;
	tm.tm_year = rt.tm_year;
	tm.tm_isdst = -1;
	t = local ? mktime(&tm) : from_utc(&tm);
	if (mode == 's') {
		struct timespec ts = { t, 0 };
		if (clock_settime(CLOCK_REALTIME, &ts) < 0) {
			fprintf(stderr, "hwclock: cannot set the system clock: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	{
		char buf[64];
		localtime_r(&t, &tm);
		strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S%z", &tm);
		puts(buf);
	}
	return 0;
}
