#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct pattern {
	const char *text;
	struct regex *re;
	long number, offset, repeat;
	int skip, forever;
};

static char *data, **line;
static size_t size;
static long lines, next, searched;
static const char *prefix = "xx", *format;
static int digits = 2, keep, quiet, elide, files;
static long made;
static char name[4096];

static void clean(void)
{
	if (!keep)
		while (made > 0) {
			int n = snprintf(name, sizeof name, "%s", prefix);
			made--;
			if (format)
				snprintf(name + n, sizeof name - n, format, (int)made);
			else
				snprintf(name + n, sizeof name - n, "%0*d", digits, (int)made);
			unlink(name);
		}
}

static void fatal(const char *what, const char *arg)
{
	fflush(stdout);
	fprintf(stderr, "csplit: '%s': %s\n", arg, what);
	clean();
	exit(1);
}

static void *need(void *p)
{
	if (!p)
		fatal("out of memory", "");
	return p;
}

static void save(long end)
{
	size_t bytes = line[end] - line[next];
	FILE *f;
	int n;
	if (elide && !bytes) {
		next = end;
		return;
	}
	n = snprintf(name, sizeof name, "%s", prefix);
	if (n < (int)sizeof name)
		n += format ? snprintf(name + n, sizeof name - n, format, files) :
			snprintf(name + n, sizeof name - n, "%0*d", digits, files);
	if (n >= (int)sizeof name)
		fatal("name too long", prefix);
	if (!(f = fopen(name, "w")))
		fatal(strerror(errno), name);
	files++;
	made++;
	fwrite(line[next], 1, bytes, f);
	if (fflush(f) || ferror(f) || fclose(f))
		fatal(strerror(errno), name);
	if (!quiet)
		printf("%lu\n", (unsigned long)bytes);
	next = end;
}

static void count(struct pattern *p, long turn)
{
	long end = p->number * (turn + 1) - 1;
	if (end >= lines) {
		save(lines);
		fatal("line number out of range", p->text);
	}
	if (end < next)
		end = next;
	save(end);
	searched = end;
}

static int search(struct pattern *p)
{
	const char *from, *to;
	long at, end;
	for (at = searched; at < lines; at++) {
		size_t n = line[at + 1] - line[at];
		char last;
		int hit;
		n -= n && line[at][n - 1] == '\n';
		last = line[at][n];
		line[at][n] = 0;
		hit = rx_search(p->re, line[at], line[at], 0, &from, &to);
		line[at][n] = last;
		if (hit)
			break;
	}
	if (at >= lines) {
		if (!p->skip)
			save(lines);
		if (p->forever)
			return 0;
		fatal("match not found", p->text);
	}
	end = at + p->offset;
	if (end < next || end > lines) {
		if (!p->skip)
			save(end < next ? next : lines);
		fatal("line number out of range", p->text);
	}
	if (p->skip)
		next = end;
	else
		save(end);
	searched = (p->offset > 0 ? end : at) + 1;
	return 1;
}

static void load(const char *path)
{
	FILE *f = strcmp(path, "-") ? fopen(path, "r") : stdin;
	size_t cap = 0, got;
	long room = 0;
	if (!f)
		fatal(strerror(errno), path);
	do {
		if (cap - size < 4096)
			data = need(realloc(data, cap = cap * 2 + 8192));
		got = fread(data + size, 1, cap - size - 1, f);
		size += got;
	} while (got);
	if (ferror(f))
		fatal(strerror(errno), path);
	data[size] = 0;
	for (char *p = data;;) {
		char *q;
		if (lines + 2 > room)
			line = need(realloc(line, (room = room * 2 + 64) * sizeof *line));
		line[lines] = p;
		if (p == data + size)
			break;
		lines++;
		q = memchr(p, '\n', data + size - p);
		p = q ? q + 1 : data + size;
	}
}

static int plain_format(const char *s)
{
	int seen = 0;
	for (; *s; s++) {
		if (*s != '%')
			continue;
		if (s[1] == '%') {
			s++;
			continue;
		}
		s += 1 + strspn(s + 1, "-+ #0");
		if (strspn(s, "0123456789") > 3)
			return 0;
		s += strspn(s, "0123456789");
		if (*s == '.') {
			if (strspn(s + 1, "0123456789") > 3)
				return 0;
			s += 1 + strspn(s + 1, "0123456789");
		}
		if (!*s || !strchr("diuoxX", *s) || seen++)
			return 0;
	}
	return seen;
}

static long number(const char *s, char **end)
{
	long n;
	errno = 0;
	n = strtol(s, end, 10);
	if (*end == s || errno || n > INT_MAX || n < -INT_MAX)
		fatal("invalid number", s);
	return n;
}

static long parse(int argc, char **argv, struct pattern *p)
{
	long n = 0, before = 0;
	for (int i = 0; i < argc; i++, n++) {
		char *s = argv[i], *end;
		p[n].text = s;
		if (*s == '/' || *s == '%') {
			char *close = strrchr(s + 1, *s), *re;
			if (!close)
				fatal("closing delimiter missing", s);
			p[n].skip = *s == '%';
			re = need(malloc(close - s));
			memcpy(re, s + 1, close - s - 1);
			re[close - s - 1] = 0;
			if (!(p[n].re = rx_compile(re, 0)))
				fatal("invalid regular expression", s);
			free(re);
			end = close + 1;
			if (*end)
				p[n].offset = number(end, &end);
		} else {
			if (!isdigit((unsigned char)*s))
				fatal("invalid pattern", s);
			p[n].number = number(s, &end);
			if (!p[n].number)
				fatal("line number must be greater than zero", s);
			if (p[n].number < before)
				fatal("line number is smaller than the preceding one", s);
			before = p[n].number;
		}
		if (*end)
			fatal("invalid pattern", s);
		if (i + 1 < argc && argv[i + 1][0] == '{') {
			s = argv[++i];
			if (!strcmp(s, "{*}")) {
				p[n].forever = 1;
				continue;
			}
			if (!isdigit((unsigned char)s[1]))
				fatal("invalid repeat count", s);
			p[n].repeat = number(s + 1, &end);
			if (strcmp(end, "}"))
				fatal("invalid repeat count", s);
		}
	}
	return n;
}

int main(int argc, char **argv)
{
	struct pattern *p;
	char *end;
	long n;
	int c;
	while ((c = getopt(argc, argv, "+b:f:kn:sz")) != -1)
		switch (c) {
		case 'b':
			format = optarg;
			if (!plain_format(format))
				fatal("invalid suffix format", format);
			break;
		case 'f': prefix = optarg; break;
		case 'k': keep = 1; break;
		case 'n':
			digits = number(optarg, &end);
			if (*end || digits < 1 || digits > 100)
				fatal("invalid number", optarg);
			break;
		case 's': quiet = 1; break;
		case 'z': elide = 1; break;
		default: goto usage;
		}
	if (argc - optind < 2)
		goto usage;
	p = need(calloc(argc, sizeof *p));
	n = parse(argc - optind - 1, argv + optind + 1, p);
	load(argv[optind]);
	for (long i = 0; i < n; i++)
		for (long turn = 0; p[i].forever || turn <= p[i].repeat; turn++) {
			if (p[i].re) {
				if (!search(&p[i]))
					return 0;
			} else {
				count(&p[i], turn);
			}
		}
	save(lines);
	return 0;
usage:
	fprintf(stderr, "usage: csplit [-ksz] [-b FORMAT] [-f PREFIX] [-n DIGITS] FILE PATTERN...\n");
	return 1;
}
