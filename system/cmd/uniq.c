#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int show_count, only_dup, only_uniq, icase;
static long skip_fields, skip_chars;

static const char *key(const char *s, size_t len, size_t *klen)
{
	const char *e = s + len;
	long i;
	if (len && e[-1] == '\n')
		e--;
	for (i = 0; i < skip_fields; i++) {
		while (s < e && (*s == ' ' || *s == '\t'))
			s++;
		while (s < e && *s != ' ' && *s != '\t')
			s++;
	}
	for (i = 0; i < skip_chars && s < e; i++)
		s++;
	*klen = e - s;
	return s;
}

static int same(const char *a, size_t al, const char *b, size_t bl)
{
	size_t ka, kb, i;
	const char *x = key(a, al, &ka), *y = key(b, bl, &kb);
	if (ka != kb)
		return 0;
	if (!icase)
		return !memcmp(x, y, ka);
	for (i = 0; i < ka; i++) {
		int c = (unsigned char)x[i], d = (unsigned char)y[i];
		if (c >= 'A' && c <= 'Z')
			c += 32;
		if (d >= 'A' && d <= 'Z')
			d += 32;
		if (c != d)
			return 0;
	}
	return 1;
}

static void emit(FILE *out, const char *line, size_t len, unsigned long n)
{
	if ((only_dup && n < 2) || (only_uniq && n > 1))
		return;
	if (show_count)
		fprintf(out, "%7lu ", n);
	fwrite(line, 1, len, out);
	if (!len || line[len - 1] != '\n')
		fputc('\n', out);
}

static long number(const char *s, const char *what)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (*s < '0' || *s > '9' || *end) {
		dprintf(2, "uniq: %s: '%s': Invalid argument\n", what, s);
		exit(1);
	}
	return n;
}

int main(int argc, char **argv)
{
	FILE *in = stdin, *out = stdout;
	char *prev = NULL, *line = NULL, *t;
	size_t psize = 0, lsize = 0, ts;
	ssize_t plen = -1, n;
	unsigned long dup = 0;
	int c;
	argv[0] = "uniq";
	while ((c = getopt(argc, argv, "cduif:s:")) != -1) {
		switch (c) {
		case 'c': show_count = 1; break;
		case 'd': only_dup = 1; break;
		case 'u': only_uniq = 1; break;
		case 'i': icase = 1; break;
		case 'f': skip_fields = number(optarg, "invalid number of fields to skip"); break;
		case 's': skip_chars = number(optarg, "invalid number of bytes to compare"); break;
		default:
			dprintf(2, "Try 'uniq --help' for more information.\n");
			return 1;
		}
	}
	if (argc - optind > 2) {
		dprintf(2, "uniq: extra operand '%s'\nTry 'uniq --help' for more information.\n", argv[optind + 2]);
		return 1;
	}
	if (optind < argc && strcmp(argv[optind], "-") && !(in = fopen(argv[optind], "r"))) {
		dprintf(2, "uniq: %s: %s\n", argv[optind], strerror(errno));
		return 1;
	}
	if (optind + 1 < argc && strcmp(argv[optind + 1], "-") && !(out = fopen(argv[optind + 1], "w"))) {
		dprintf(2, "uniq: %s: %s\n", argv[optind + 1], strerror(errno));
		return 1;
	}
	while ((n = getline(&line, &lsize, in)) > 0) {
		if (plen >= 0 && same(prev, plen, line, n)) {
			dup++;
			continue;
		}
		if (plen >= 0)
			emit(out, prev, plen, dup);
		t = prev;
		ts = psize;
		prev = line;
		psize = lsize;
		plen = n;
		line = t;
		lsize = ts;
		dup = 1;
	}
	if (plen >= 0)
		emit(out, prev, plen, dup);
	if (out != stdout && fclose(out)) {
		dprintf(2, "uniq: write error: %s\n", strerror(errno));
		return 1;
	}
	return 0;
}
