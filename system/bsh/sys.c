#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include "bsh.h"

static const struct limit {
	char letter;
	int id;
	int unit;
	const char *name;
	const char *measure;
} limits[] = {
	{ 'R', RLIMIT_RTTIME, 1, "real-time non-blocking time", "microseconds, " },
	{ 'c', RLIMIT_CORE, 1024, "core file size", "blocks, " },
	{ 'd', RLIMIT_DATA, 1024, "data seg size", "kbytes, " },
	{ 'e', RLIMIT_NICE, 1, "scheduling priority", "" },
	{ 'f', RLIMIT_FSIZE, 1024, "file size", "blocks, " },
	{ 'i', RLIMIT_SIGPENDING, 1, "pending signals", "" },
	{ 'l', RLIMIT_MEMLOCK, 1024, "max locked memory", "kbytes, " },
	{ 'm', RLIMIT_RSS, 1024, "max memory size", "kbytes, " },
	{ 'n', RLIMIT_NOFILE, 1, "open files", "" },
	{ 'p', -1, 1, "pipe size", "512 bytes, " },
	{ 'q', RLIMIT_MSGQUEUE, 1, "POSIX message queues", "bytes, " },
	{ 'r', RLIMIT_RTPRIO, 1, "real-time priority", "" },
	{ 's', RLIMIT_STACK, 1024, "stack size", "kbytes, " },
	{ 't', RLIMIT_CPU, 1, "cpu time", "seconds, " },
	{ 'u', RLIMIT_NPROC, 1, "max user processes", "" },
	{ 'v', RLIMIT_AS, 1024, "virtual memory", "kbytes, " },
	{ 'x', RLIMIT_LOCKS, 1, "file locks", "" },
};

#define NLIMITS ((int)(sizeof limits / sizeof *limits))

static void limit_show(const struct limit *l, int hard, int label)
{
	struct rlimit r = { 8, 8 };
	char tag[32];
	rlim_t v;
	if (l->id >= 0)
		getrlimit(l->id, &r);
	v = hard ? r.rlim_max : r.rlim_cur;
	if (label) {
		snprintf(tag, sizeof tag, "(%s-%c) ", l->measure, l->letter);
		printf("%-20s %20s", l->name, tag);
	}
	if (v == RLIM_INFINITY)
		printf("unlimited\n");
	else
		printf("%lu\n", v / l->unit);
}

static int limit_set(const struct limit *l, const char *s, int which)
{
	struct rlimit r;
	rlim_t v = 0;
	const char *p;
	if (l->id < 0 || getrlimit(l->id, &r) < 0) {
		sherr("ulimit: %s: cannot modify limit: Invalid argument\n", l->name);
		return 1;
	}
	if (!strcmp(s, "unlimited")) {
		v = RLIM_INFINITY;
	} else if (!strcmp(s, "hard")) {
		v = r.rlim_max;
	} else if (!strcmp(s, "soft")) {
		v = r.rlim_cur;
	} else {
		for (p = s; *p >= '0' && *p <= '9'; p++)
			v = v * 10 + *p - '0';
		if (*p || p == s) {
			sherr("ulimit: %s: invalid number\n", s);
			return 1;
		}
		v *= l->unit;
	}
	if (which & 1)
		r.rlim_cur = v;
	if (which & 2)
		r.rlim_max = v;
	if (setrlimit(l->id, &r) < 0) {
		sherr("ulimit: %s: cannot modify limit: %s\n", l->name, strerror(errno));
		return 1;
	}
	return 0;
}

int b_ulimit(int argc, char **argv)
{
	int i, k, n = 0, which = 0, all = 0, picks[NLIMITS];
	const char *c;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'S' || *c == 'H') {
				which |= *c == 'S' ? 1 : 2;
				continue;
			}
			if (*c == 'a') {
				all = 1;
				continue;
			}
			for (k = 0; k < NLIMITS && limits[k].letter != *c; k++)
				;
			if (k == NLIMITS) {
				sherr("ulimit: -%c: invalid option\n", *c);
				return 2;
			}
			if (n < NLIMITS)
				picks[n++] = k;
		}
	}
	if (all) {
		for (k = 0; k < NLIMITS; k++)
			limit_show(&limits[k], which == 2, 1);
		return 0;
	}
	if (!n)
		picks[n++] = 4;
	if (i < argc)
		return limit_set(&limits[picks[n - 1]], argv[i], which ? which : 3);
	for (k = 0; k < n; k++)
		limit_show(&limits[picks[k]], which == 2, n > 1);
	return 0;
}

static void put_symbolic(mode_t m)
{
	int i, bits;
	for (i = 6; i >= 0; i -= 3) {
		bits = ~m >> i & 7;
		printf("%c=%s%s%s%s", i == 6 ? 'u' : i == 3 ? 'g' : 'o', bits & 4 ? "r" : "", bits & 2 ? "w" : "",
		       bits & 1 ? "x" : "", i ? "," : "\n");
	}
}

static int symbolic(const char *s, mode_t *mask)
{
	mode_t allow = ~*mask & 0777, who, bits;
	char op;
	for (;;) {
		for (who = 0; *s && strchr("ugoa", *s); s++)
			who |= *s == 'u' ? 0700 : *s == 'g' ? 070 : *s == 'o' ? 07 : 0777;
		if (!who)
			who = 0777;
		if (!*s || !strchr("=+-", *s))
			return -1;
		while (*s && strchr("=+-", *s)) {
			op = *s++;
			for (bits = 0; *s && strchr("rwxX", *s); s++)
				bits |= *s == 'r' ? 0444 : *s == 'w' ? 0222 : 0111;
			bits &= who;
			allow = op == '+' ? allow | bits : op == '-' ? allow & ~bits : (allow & ~who) | bits;
		}
		if (!*s)
			break;
		if (*s++ != ',')
			return -1;
	}
	*mask = ~allow & 0777;
	return 0;
}

int b_umask(int argc, char **argv)
{
	int i, words = 0, reusable = 0;
	mode_t m = umask(0);
	long v = 0;
	const char *p;
	umask(m);
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (p = argv[i] + 1; *p; p++) {
			if (*p == 'S') {
				words = 1;
			} else if (*p == 'p') {
				reusable = 1;
			} else {
				sherr("umask: -%c: invalid option\n", *p);
				return 2;
			}
		}
	if (i == argc) {
		printf("%s", reusable ? words ? "umask -S " : "umask " : "");
		if (words)
			put_symbolic(m);
		else
			printf("%04o\n", (unsigned)m);
		return 0;
	}
	if (argv[i][0] >= '0' && argv[i][0] <= '9') {
		for (p = argv[i]; *p >= '0' && *p <= '7' && v <= 0777; p++)
			v = v * 8 + *p - '0';
		if (*p || v > 0777) {
			sherr("umask: %s: octal number out of range\n", argv[i]);
			return 1;
		}
		m = v;
	} else if (symbolic(argv[i], &m) < 0) {
		sherr("umask: %s: invalid symbolic mode\n", argv[i]);
		return 1;
	}
	umask(m);
	if (words)
		put_symbolic(m);
	return 0;
}

static void clock_text(const struct timeval *tv, const char *end)
{
	printf("%ldm%ld.%03lds%s", (long)tv->tv_sec / 60, (long)tv->tv_sec % 60, (long)tv->tv_usec / 1000, end);
}

int b_times(int argc, char **argv)
{
	struct rusage r;
	(void)argc;
	(void)argv;
	getrusage(RUSAGE_SELF, &r);
	clock_text(&r.ru_utime, " ");
	clock_text(&r.ru_stime, "\n");
	getrusage(RUSAGE_CHILDREN, &r);
	clock_text(&r.ru_utime, " ");
	clock_text(&r.ru_stime, "\n");
	return 0;
}

static long micros(const struct timeval *tv)
{
	return tv->tv_sec * 1000000L + tv->tv_usec;
}

void time_read(long *t)
{
	struct timeval now;
	struct rusage a, b;
	gettimeofday(&now, NULL);
	getrusage(RUSAGE_SELF, &a);
	getrusage(RUSAGE_CHILDREN, &b);
	t[0] = micros(&now);
	t[1] = micros(&a.ru_utime) + micros(&b.ru_utime);
	t[2] = micros(&a.ru_stime) + micros(&b.ru_stime);
}

static void put_time(struct sbuf *o, long us, int prec, int minutes)
{
	char buf[64];
	long sec = us / 1000000, frac = us % 1000000;
	int i;
	if (minutes) {
		snprintf(buf, sizeof buf, "%ldm", sec / 60);
		sb_puts(o, buf);
		sec %= 60;
	}
	for (i = prec; i < 6; i++)
		frac /= 10;
	if (prec)
		snprintf(buf, sizeof buf, "%ld.%0*ld", sec, prec, frac);
	else
		snprintf(buf, sizeof buf, "%ld", sec);
	sb_puts(o, buf);
	if (minutes)
		sb_putc(o, 's');
}

void time_print(const long *from, int posix)
{
	struct sbuf o = { 0 };
	const char *f = posix ? "real %2R\nuser %2U\nsys %2S" : var_get("TIMEFORMAT"), *q;
	long t[3];
	int prec, minutes, i;
	time_read(t);
	for (i = 0; i < 3; i++)
		t[i] = t[i] > from[i] ? t[i] - from[i] : 0;
	if (!f)
		f = "\nreal\t%3lR\nuser\t%3lU\nsys\t%3lS";
	if (!*f)
		return;
	for (; *f; f++) {
		if (*f != '%' || !f[1]) {
			sb_putc(&o, *f);
			continue;
		}
		q = f + 1;
		prec = 3;
		minutes = 0;
		if (*q >= '0' && *q <= '9')
			prec = *q++ - '0';
		if (prec > 6)
			prec = 6;
		if (*q == 'l') {
			minutes = 1;
			q++;
		}
		if (*q == 'P')
			put_time(&o, t[0] ? (t[1] + t[2]) * 100 / t[0] * 1000000 : 0, 2, 0);
		else if (*q == 'R' || *q == 'U' || *q == 'S')
			put_time(&o, t[*q == 'R' ? 0 : *q == 'U' ? 1 : 2], prec, minutes);
		else if (*q == '%')
			sb_putc(&o, '%');
		else {
			sherr("TIMEFORMAT: `%c': invalid format character\n", *q ? *q : '%');
			free(o.s);
			return;
		}
		f = q;
	}
	sb_putc(&o, '\n');
	write_all(2, o.s, o.len);
	free(o.s);
}

static int next_record(int fd, char delim, int exact, struct sbuf *rest, size_t *pos, struct sbuf *line)
{
	char buf[4096], *e;
	ssize_t r;
	size_t n;
	line->len = 0;
	for (;;) {
		if (*pos < rest->len) {
			e = memchr(rest->s + *pos, delim, rest->len - *pos);
			n = e ? (size_t)(e - rest->s) + 1 - *pos : rest->len - *pos;
			sb_put(line, rest->s + *pos, n);
			*pos += n;
			if (e)
				return 1;
		}
		rest->len = *pos = 0;
		r = read(fd, buf, exact ? 1 : sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return line->len != 0;
		sb_put(rest, buf, r);
	}
}

static void callback(const char *fn, long idx, const char *line)
{
	struct sbuf b = { 0 };
	char num[32], *q = full_quote(line);
	snprintf(num, sizeof num, " %ld ", idx);
	sb_puts(&b, fn);
	sb_puts(&b, num);
	sb_puts(&b, q);
	run_source(b.s, NULL);
	free(q);
	free(b.s);
}

int b_mapfile(int argc, char **argv)
{
	struct sbuf rest = { 0 }, line = { 0 };
	const char *name = "MAPFILE", *fn = NULL, *val, *c;
	long max = 0, origin = 0, skip = 0, every = 5000, fd = 0, idx, n = 0, *num;
	int i, trim = 0, keep = 0, st = 0;
	char delim = '\n', *e;
	size_t pos = 0;

	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 't') {
				trim = 1;
				continue;
			}
			if (!strchr("dnOsuCc", *c)) {
				sherr("%s: -%c: invalid option\n", argv[0], *c);
				return 2;
			}
			val = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : NULL;
			if (!val) {
				sherr("%s: -%c: option requires an argument\n", argv[0], *c);
				return 2;
			}
			num = *c == 'n' ? &max : *c == 'O' ? &origin : *c == 's' ? &skip : *c == 'u' ? &fd : &every;
			if (*c == 'd') {
				delim = *val;
			} else if (*c == 'C') {
				fn = val;
			} else {
				keep |= *c == 'O';
				*num = strtol(val, &e, 10);
				if (*e || e == val || *num < 0 || (*c == 'c' && !*num)) {
					sherr("%s: %s: invalid number\n", argv[0], val);
					return 1;
				}
			}
			break;
		}
	}
	if (i < argc)
		name = argv[i];
	if (!is_name(name)) {
		sherr("%s: `%s': not a valid identifier\n", argv[0], name);
		return 1;
	}
	if (read(fd, &delim, 0) < 0) {
		sherr("%s: %ld: invalid file descriptor: %s\n", argv[0], fd, strerror(errno));
		return 1;
	}
	if (arr_kind(name) == 2) {
		sherr("%s: %s: not an indexed array\n", argv[0], name);
		return 1;
	}
	if (keep ? arr_make(name, 1) < 0 : arr_clear(name, 1) < 0)
		return 1;
	while (skip-- > 0 && next_record(fd, delim, max > 0, &rest, &pos, &line))
		;
	for (idx = origin; (!max || n < max) && next_record(fd, delim, max > 0, &rest, &pos, &line); idx++) {
		n++;
		if (line.s[line.len - 1] == delim && (trim || !delim))
			line.len--;
		sb_putc(&line, 0);
		if (fn && n % every == 0)
			callback(fn, idx, line.s);
		if (arr_set(name, idx, NULL, line.s, 0) < 0) {
			st = 1;
			break;
		}
	}
	free(rest.s);
	free(line.s);
	return st;
}
