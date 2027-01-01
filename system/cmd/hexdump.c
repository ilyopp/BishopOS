#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	unsigned char buf[16], prev[16];
	int c, canon = 0, have_prev = 0, starred = 0, verbose = 0;
	long long off = 0, skip = 0, len = -1;
	size_t n;
	FILE *f = stdin;
	while ((c = getopt(argc, argv, "Cvs:n:")) != -1)
		switch (c) {
		case 'C': canon = 1; break;
		case 'v': verbose = 1; break;
		case 's': skip = strtoll(optarg, NULL, 0); break;
		case 'n': len = strtoll(optarg, NULL, 0); break;
		default:
			fprintf(stderr, "usage: hexdump [-C] [-v] [-s SKIP] [-n LEN] [FILE]\n");
			return 1;
		}
	if (optind < argc && !(f = fopen(argv[optind], "rb"))) {
		perror(argv[optind]);
		return 1;
	}
	for (; skip > 0 && getc(f) != EOF; skip--)
		off++;
	while (len != 0 && (n = fread(buf, 1, len >= 0 && len < 16 ? (size_t)len : 16, f)) > 0) {
		size_t i;
		if (len > 0)
			len -= n;
		if (!verbose && have_prev && n == 16 && !memcmp(buf, prev, 16)) {
			if (!starred)
				puts("*");
			starred = 1;
			off += n;
			continue;
		}
		starred = 0;
		if (canon) {
			printf("%08llx ", off);
			for (i = 0; i < 16; i++) {
				if (i == 8)
					putchar(' ');
				if (i < n)
					printf(" %02x", buf[i]);
				else
					printf("   ");
			}
			printf("  |");
			for (i = 0; i < n; i++)
				putchar(buf[i] >= 32 && buf[i] < 127 ? buf[i] : '.');
			puts("|");
		} else {
			printf("%07llx", off);
			for (i = 0; i < 16; i += 2)
				if (i < n)
					printf(" %04x", buf[i] | (i + 1 < n ? buf[i + 1] << 8 : 0));
				else
					printf("     ");
			putchar('\n');
		}
		memcpy(prev, buf, n);
		have_prev = n == 16;
		off += n;
	}
	printf(canon ? "%08llx\n" : "%07llx\n", off);
	return 0;
}
