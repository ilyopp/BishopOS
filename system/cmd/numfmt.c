#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NONE, AUTO, SI, IEC, IECI };
enum { UP, DOWN, FROM_ZERO, TO_ZERO, NEAREST };

static const char units[] = "KMGTPEZYRQ";
static int from, to, rounding = FROM_ZERO, delim = -1;
static long padding, places = -1, header;
static long double from_unit = 1, to_unit = 1;
static const char *suffix = "", *fields = "1", *before = "", *after = "";
static int invalid, failed, zero;

static void fatal(const char *what, const char *arg)
{
	fflush(stdout);
	fprintf(stderr, "numfmt: %s '%s'\n", what, arg);
	exit(1);
}

static int pick(const char *s, const char *const *list)
{
	for (int i = 0; list[i]; i++)
		if (!strcmp(list[i], s))
			return i;
	fatal("invalid argument", s);
	return 0;
}

static long integer(const char *s)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (end == s || *end || n > 1000000 || n < -1000000)
		fatal("invalid number", s);
	return n;
}

static long double scale(const char **s, int mode)
{
	const char *u = **s ? strchr(units, **s == 'k' ? 'K' : **s) : NULL;
	long double r = 1, base = mode == SI ? 1000 : 1024;
	if (!u)
		return 1;
	++*s;
	if (mode == AUTO) {
		base = **s == 'i' ? 1024 : 1000;
		*s += **s == 'i';
	} else if (mode == IECI) {
		if (**s != 'i')
			return 0;
		++*s;
	}
	for (int i = u - units; i >= 0; i--)
		r *= base;
	return r;
}

static long double unit(const char *s)
{
	char *end;
	const char *p;
	long double n = isdigit((unsigned char)*s) ? strtoull(s, &end, 10) : 1;
	p = isdigit((unsigned char)*s) ? end : s;
	n *= scale(&p, AUTO);
	if (!*s || *p || n < 1)
		fatal("invalid unit size:", s);
	return n;
}

static long double rounded(long double v)
{
	long double t, away;
	if (fabsl(v) >= 9e18L)
		return v;
	t = (long long)v;
	if (t == v)
		return v;
	away = v < 0 ? t - 1 : t + 1;
	switch (rounding) {
	case UP: return v > 0 ? away : t;
	case DOWN: return v < 0 ? away : t;
	case FROM_ZERO: return away;
	case TO_ZERO: return t;
	}
	return fabsl(v - t) >= 0.5L ? away : t;
}

static long double powl10(long n)
{
	long double r = 1;
	while (n-- > 0)
		r *= 10;
	return r;
}

static const char *parse(const char *s, size_t n, long double *v, long *digits)
{
	static char buf[128];
	const char *p = buf;
	char *end, number[128];
	size_t k = strlen(suffix), len;
	long double by;
	if (n >= sizeof buf)
		return "value too long";
	memcpy(buf, s, n);
	buf[n] = 0;
	if (k && n > k && !strcmp(buf + n - k, suffix))
		buf[n - k] = 0;
	p += *p == '-';
	len = strspn(p, "0123456789");
	*digits = 0;
	if (p[len] == '.') {
		*digits = strspn(p + len + 1, "0123456789");
		if (!*digits)
			return "invalid number";
		len += *digits + 1;
	}
	if (!len)
		return "invalid number";
	p += len;
	memcpy(number, buf, p - buf);
	number[p - buf] = 0;
	*v = strtold(number, &end);
	if (p - buf - (*buf == '-') - (*digits > 0) > 18 + (to ? 9 : 0))
		return "value too large to be converted";
	if (!*p)
		return NULL;
	if (from == NONE)
		return strchr(units, *p == 'k' ? 'K' : *p) ? "rejecting suffix in input (consider using --from)" : "invalid suffix in input";
	by = scale(&p, from);
	if (!by)
		return "missing 'i' suffix in input";
	if (by == 1 || *p)
		return "invalid suffix in input";
	*v *= by;
	*digits = 0;
	return NULL;
}

static int render(char *out, size_t size, long double v, long digits)
{
	long double base = to == SI ? 1000 : 1024, ten;
	int power = 0, show;
	if (places >= 0)
		digits = places;
	if (to == NONE) {
		ten = powl10(digits);
		v = rounded(v * ten) / ten + 0.0L;
		return snprintf(out, size, "%.*Lf", (int)digits, v);
	}
	while (fabsl(v) >= base && power < 10) {
		v /= base;
		power++;
	}
	show = places >= 0 ? places : fabsl(v) < 10;
	if (places > power * 3)
		show = power * 3;
	ten = powl10(show);
	v = rounded(v * ten) / ten + 0.0L;
	if (fabsl(v) >= base && power < 10) {
		v /= base;
		power++;
	}
	show = places >= 0 ? places : power && v != 0 && fabsl(v) < 10;
	if (!power)
		return snprintf(out, size, "%.*Lf", show, v);
	return snprintf(out, size, "%.*Lf%c%s", show, v, to == SI && power == 1 ? 'k' : units[power - 1], to == IECI ? "i" : "");
}

static void convert(const char *s, size_t n, int nth)
{
	char out[512];
	const char *t = s, *error;
	long double v;
	long digits, pad = padding;
	size_t len = n;
	while (len && (*t == ' ' || *t == '\t')) {
		t++;
		len--;
	}
	if (!pad && delim < 0 && (t > s || nth > 1))
		pad = n;
	error = parse(t, len, &v, &digits);
	if (!error && to == NONE && fabsl(v * from_unit / to_unit) >= powl10(19 - (places >= 0 ? places : digits)))
		error = "value too large to be printed (consider using --to)";
	if (error) {
		if (invalid != 3) {
			fflush(stdout);
			fprintf(stderr, "numfmt: %s: '%.*s'\n", error, (int)len, t);
		}
		if (!invalid)
			exit(2);
		failed |= invalid == 1;
		fwrite(s, 1, n, stdout);
		return;
	}
	if (from_unit != 1 || to_unit != 1)
		v = v * from_unit / to_unit;
	len = render(out, sizeof out - 64, v, digits);
	if (strlen(suffix) < 64)
		strcpy(out + len, suffix);
	fputs(before, stdout);
	printf("%*s", (int)pad, out);
	fputs(after, stdout);
}

static int chosen(long n)
{
	const char *p = fields;
	while (*p) {
		char *end;
		long a = 1, b;
		if (*p != '-') {
			a = strtol(p, &end, 10);
			if (end == p || a < 1)
				fatal("invalid field value", fields);
			p = end;
		}
		b = a;
		if (*p == '-') {
			b = strtol(++p, &end, 10);
			if (end == p)
				b = n;
			p = end;
		}
		if (*p && *p != ',')
			fatal("invalid field value", fields);
		if (n >= a && n <= b)
			return 1;
		p += *p == ',';
	}
	return 0;
}

static void line(char *s)
{
	for (long n = 1;; n++) {
		size_t len;
		if (delim >= 0) {
			char *e = strchr(s, delim);
			len = e ? (size_t)(e - s) : strlen(s);
		} else {
			len = strspn(s, " \t");
			len += strcspn(s + len, " \t");
		}
		if (chosen(n))
			convert(s, len, n);
		else
			fwrite(s, 1, len, stdout);
		s += len;
		if (!*s)
			return;
		putchar(delim >= 0 ? delim : ' ');
		s++;
	}
}

static void layout(char *f)
{
	char *p = f, *end;
	before = f;
	while (*p && (*p != '%' || p[1] == '%'))
		p += *p == '%' ? 2 : 1;
	if (!*p)
		fatal("format has no % directive:", f);
	*p++ = 0;
	if (*p == '-' || isdigit((unsigned char)*p)) {
		padding = strtol(p, &end, 10);
		p = end;
	}
	if (*p == '.') {
		places = strtol(p + 1, &end, 10);
		p = end;
	}
	if (*p != 'f' || places > 18 || padding > 1000000 || padding < -1000000)
		fatal("invalid format near", p);
	after = p + 1;
	if (strchr(after, '%'))
		fatal("format has too many % directives:", after);
}

int main(int argc, char **argv)
{
	static const char *const modes[] = { "none", "auto", "si", "iec", "iec-i", NULL };
	static const char *const rounds[] = { "up", "down", "from-zero", "towards-zero", "nearest", NULL };
	static const char *const bad[] = { "abort", "fail", "warn", "ignore", NULL };
	static const char *const names[] = { "from", "to", "from-unit", "to-unit", "padding", "field",
		"delimiter", "header", "round", "suffix", "format", "invalid", "zero-terminated", NULL };
	char *buf = NULL;
	size_t cap = 0;
	ssize_t n;
	int i;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] && !isdigit((unsigned char)argv[i][1]); i++) {
		char *a = argv[i], *v = NULL;
		int k;
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (!strncmp(a, "--", 2)) {
			if ((v = strchr(a, '=')))
				*v++ = 0;
			for (k = 0; names[k] && strcmp(names[k], a + 2); k++)
				;
		} else {
			k = a[1] == 'd' ? 6 : a[1] == 'z' && !a[2] ? 12 : 13;
			if (k == 6 && a[2])
				v = a + 2;
		}
		if (k < 12 && k != 7 && !v && !(v = argv[++i]))
			k = 13;
		switch (k) {
		case 0: from = pick(v, modes); break;
		case 1:
			if ((to = pick(v, modes)) == AUTO)
				fatal("invalid argument", v);
			break;
		case 2: from_unit = unit(v); break;
		case 3: to_unit = unit(v); break;
		case 4:
			if (!(padding = integer(v)))
				fatal("invalid padding value", v);
			break;
		case 5: fields = v; chosen(1); break;
		case 6:
			if (*v && v[1])
				fatal("the delimiter must be one character:", v);
			delim = (unsigned char)*v;
			break;
		case 7:
			if ((header = v ? integer(v) : 1) < 1)
				fatal("invalid header value", v);
			break;
		case 8: rounding = pick(v, rounds); break;
		case 9: suffix = v; break;
		case 10: layout(v); break;
		case 11: invalid = pick(v, bad); break;
		case 12: zero = 1; break;
		default:
			fprintf(stderr, "usage: numfmt [-z] [-d CHAR] [--from=UNIT] [--to=UNIT] [--from-unit=N] [--to-unit=N]\n"
				"       [--field=LIST] [--format=FORMAT] [--header[=N]] [--invalid=MODE] [--padding=N]\n"
				"       [--round=METHOD] [--suffix=TEXT] [NUMBER...]\n");
			return 1;
		}
	}
	if (i < argc) {
		for (; i < argc; i++) {
			line(argv[i]);
			putchar(zero ? 0 : '\n');
		}
		return failed ? 2 : 0;
	}
	while ((n = getdelim(&buf, &cap, zero ? 0 : '\n', stdin)) > 0) {
		int end = buf[n - 1] == (zero ? 0 : '\n');
		if (end)
			buf[n - 1] = 0;
		if (header > 0) {
			header--;
			fputs(buf, stdout);
		} else {
			line(buf);
		}
		if (end)
			putchar(zero ? 0 : '\n');
	}
	return failed ? 2 : 0;
}
