#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char b32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
static int col, wrap = 76;

static void out(char c)
{
	putchar(c);
	if (wrap && ++col == wrap) {
		putchar('\n');
		col = 0;
	}
}

static int value(const char *set, int c)
{
	const char *p = c ? strchr(set, c) : NULL;
	return p ? (int)(p - set) : -1;
}

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int base32 = !strcmp(me, "base32"), decode = 0, ignore = 0, c, bits = base32 ? 5 : 6, nbits = 0, ch, n = 0;
	unsigned long acc = 0;
	const char *set = base32 ? b32 : b64;
	FILE *f = stdin;
	while ((c = getopt(argc, argv, "diw:")) != -1)
		switch (c) {
		case 'd': decode = 1; break;
		case 'i': ignore = 1; break;
		case 'w': wrap = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-d] [-i] [-w COLS] [FILE]\n", me);
			return 1;
		}
	if (optind < argc && strcmp(argv[optind], "-") && !(f = fopen(argv[optind], "rb"))) {
		perror(argv[optind]);
		return 1;
	}
	if (decode) {
		while ((ch = getc(f)) != EOF) {
			int v;
			if (ch == '=' || ch == '\n' || ch == '\r')
				continue;
			if ((v = value(set, ch)) < 0) {
				if (ignore)
					continue;
				fprintf(stderr, "%s: invalid input\n", me);
				return 1;
			}
			acc = acc << bits | (unsigned long)v;
			nbits += bits;
			if (nbits >= 8) {
				nbits -= 8;
				putchar((int)(acc >> nbits & 0xff));
			}
		}
		return 0;
	}
	while ((ch = getc(f)) != EOF) {
		acc = acc << 8 | (unsigned)ch;
		nbits += 8;
		n++;
		while (nbits >= bits) {
			nbits -= bits;
			out(set[acc >> nbits & ((1u << bits) - 1)]);
		}
	}
	if (nbits)
		out(set[acc << (bits - nbits) & ((1u << bits) - 1)]);
	if (base32)
		for (c = n % 5 ? (8 - (n % 5 * 8 + 4) / 5) : 0; c > 0; c--)
			out('=');
	else
		for (c = n % 3 ? 3 - n % 3 : 0; c > 0; c--)
			out('=');
	if (col)
		putchar('\n');
	return 0;
}
