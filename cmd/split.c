#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int suffix = 2, digits;
static const char *prefix = "x";
static long long index_;
static FILE *out;

static int next_file(void)
{
	char name[4096], sfx[32];
	long long v = index_++, lim = 1;
	int i;
	for (i = 0; i < suffix; i++)
		lim *= digits ? 10 : 26;
	if (v >= lim) {
		fprintf(stderr, "split: output file suffixes exhausted\n");
		return -1;
	}
	for (i = suffix - 1; i >= 0; i--) {
		sfx[i] = digits ? '0' + v % 10 : 'a' + v % 26;
		v /= digits ? 10 : 26;
	}
	sfx[suffix] = 0;
	snprintf(name, sizeof name, "%s%s", prefix, sfx);
	if (out && fclose(out)) {
		perror("split");
		return -1;
	}
	if (!(out = fopen(name, "w"))) {
		fprintf(stderr, "split: %s: %s\n", name, strerror(errno));
		return -1;
	}
	return 0;
}

static long long size(const char *s)
{
	char *end;
	long long v = strtoll(s, &end, 10);
	switch (*end) {
	case 'k': case 'K': v <<= 10; break;
	case 'm': case 'M': v <<= 20; break;
	case 'g': case 'G': v <<= 30; break;
	case 0: break;
	default: return -1;
	}
	return end == s || v <= 0 ? -1 : v;
}

int main(int argc, char **argv)
{
	long long lines = 1000, bytes = 0, used = 0;
	int c, ch;
	FILE *in;
	while ((c = getopt(argc, argv, "l:b:a:d")) != -1)
		switch (c) {
		case 'l': lines = size(optarg); bytes = 0; break;
		case 'b': bytes = size(optarg); break;
		case 'a': suffix = atoi(optarg); break;
		case 'd': digits = 1; break;
		default: goto usage;
		}
	if (lines < 0 || bytes < 0 || suffix < 1 || suffix > 30)
		goto usage;
	if (optind < argc && strcmp(argv[optind], "-")) {
		if (!(in = fopen(argv[optind], "rb"))) {
			perror(argv[optind]);
			return 1;
		}
	} else
		in = stdin;
	if (optind + 1 < argc)
		prefix = argv[optind + 1];
	while ((ch = getc(in)) != EOF) {
		if (!out || (bytes ? used >= bytes : used >= lines)) {
			if (next_file() < 0)
				return 1;
			used = 0;
		}
		putc(ch, out);
		if (bytes || ch == '\n')
			used++;
	}
	if (out && fclose(out)) {
		perror("split");
		return 1;
	}
	return 0;
usage:
	fprintf(stderr, "usage: split [-l LINES | -b BYTES[K|M|G]] [-a LEN] [-d] [FILE [PREFIX]]\n");
	return 2;
}
