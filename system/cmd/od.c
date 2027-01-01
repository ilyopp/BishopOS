#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char radix = 'o', fmt = 'o';
static int size = 2, skip_dup = 1;

static void named(unsigned char c)
{
	static const char *names[] = { "nul", "soh", "stx", "etx", "eot", "enq", "ack", "bel", "bs", "ht", "nl", "vt", "ff", "cr",
				       "so", "si", "dle", "dc1", "dc2", "dc3", "dc4", "nak", "syn", "etb", "can", "em", "sub",
				       "esc", "fs", "gs", "rs", "us", "sp" };
	c &= 0x7f;
	if (c <= 32)
		printf(" %3s", names[c]);
	else if (c == 127)
		printf(" del");
	else
		printf(" %3c", c);
}

static void chr(unsigned char c)
{
	const char *e = c == 0 ? "\\0" : c == '\a' ? "\\a" : c == '\b' ? "\\b" : c == '\f' ? "\\f" : c == '\n' ? "\\n" :
			c == '\r' ? "\\r" : c == '\t' ? "\\t" : c == '\v' ? "\\v" : NULL;
	if (e)
		printf(" %3s", e);
	else if (c >= 32 && c < 127)
		printf(" %3c", c);
	else
		printf(" %03o", c);
}

static void addr(unsigned long long a)
{
	if (radix == 'n')
		return;
	printf(radix == 'x' ? "%06llx" : radix == 'd' ? "%07llu" : "%07llo", a);
}

static void line(const unsigned char *b, size_t n)
{
	size_t i;
	if (fmt == 'c' || fmt == 'a') {
		for (i = 0; i < n; i++)
			fmt == 'c' ? chr(b[i]) : named(b[i]);
		putchar('\n');
		return;
	}
	for (i = 0; i < n; i += size) {
		unsigned long long v = 0;
		int k;
		for (k = size - 1; k >= 0; k--)
			v = v << 8 | (i + k < n ? b[i + k] : 0);
		switch (fmt) {
		case 'o': printf(size == 1 ? " %03llo" : size == 2 ? " %06llo" : size == 4 ? " %011llo" : " %022llo", v); break;
		case 'x': printf(" %0*llx", size * 2, v); break;
		case 'u': printf(" %*llu", size == 1 ? 3 : size == 2 ? 5 : size == 4 ? 10 : 20, v); break;
		case 'd': {
			long long s = size == 8 ? (long long)v : (long long)(v << (64 - size * 8)) >> (64 - size * 8);
			printf(" %*lld", size == 1 ? 4 : size == 2 ? 6 : size == 4 ? 11 : 20, s);
			break;
		}
		}
	}
	putchar('\n');
}

int main(int argc, char **argv)
{
	unsigned char buf[16], prev[16];
	unsigned long long off = 0, skip = 0, limit = ~0ULL;
	int c, starred = 0, have_prev = 0, status = 0;
	FILE *f;
	size_t n;
	while ((c = getopt(argc, argv, "A:t:j:N:vcxbdoa")) != -1)
		switch (c) {
		case 'A': radix = *optarg; break;
		case 't':
			fmt = optarg[0];
			if (!strchr("oxudca", fmt))
				goto usage;
			size = optarg[1] ? atoi(optarg + 1) : fmt == 'c' || fmt == 'a' ? 1 : 4;
			if (optarg[1] == 'C')
				size = 1;
			else if (optarg[1] == 'S')
				size = 2;
			else if (optarg[1] == 'I')
				size = 4;
			else if (optarg[1] == 'L')
				size = 8;
			if (size != 1 && size != 2 && size != 4 && size != 8)
				goto usage;
			break;
		case 'j': skip = strtoull(optarg, NULL, 0); break;
		case 'N': limit = strtoull(optarg, NULL, 0); break;
		case 'v': skip_dup = 0; break;
		case 'c': fmt = 'c'; size = 1; break;
		case 'a': fmt = 'a'; size = 1; break;
		case 'x': fmt = 'x'; size = 2; break;
		case 'b': fmt = 'o'; size = 1; break;
		case 'd': fmt = 'u'; size = 2; break;
		case 'o': fmt = 'o'; size = 2; break;
		default: goto usage;
		}
	if (optind + 1 < argc) {
		fprintf(stderr, "od: one file at most\n");
		return 2;
	}
	f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "rb") : stdin;
	if (!f) {
		perror(argv[optind]);
		return 1;
	}
	for (; skip && fgetc(f) != EOF; skip--)
		off++;
	for (;;) {
		size_t want = limit < 16 ? (size_t)limit : 16;
		n = want ? fread(buf, 1, want, f) : 0;
		if (!n)
			break;
		limit -= n;
		if (skip_dup && have_prev && n == 16 && !memcmp(buf, prev, 16)) {
			if (!starred)
				puts("*");
			starred = 1;
		} else {
			starred = 0;
			addr(off);
			line(buf, n);
		}
		memcpy(prev, buf, n);
		have_prev = n == 16;
		off += n;
	}
	if (radix != 'n') {
		addr(off);
		putchar('\n');
	}
	if (f != stdin)
		fclose(f);
	return status;
usage:
	fprintf(stderr, "usage: od [-A d|o|x|n] [-t o|x|u|d|c|a[SIZE]] [-j SKIP] [-N COUNT] [-v] [-bcdox] [FILE]\n");
	return 2;
}
