#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int c, min = 4, status = 0;
	char radix = 0, *buf;
	while ((c = getopt(argc, argv, "n:t:a")) != -1)
		switch (c) {
		case 'n': min = atoi(optarg); break;
		case 't': radix = *optarg; break;
		case 'a': break;
		default:
			fprintf(stderr, "usage: strings [-n MIN] [-t d|o|x] [FILE...]\n");
			return 1;
		}
	if (min < 1)
		min = 1;
	if (!(buf = malloc(min + 1))) {
		perror("strings");
		return 1;
	}
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "rb") : stdin;
		long long off = 0, start = 0;
		int ch, n = 0;
		if (!f) {
			perror(argv[optind]);
			status = 1;
			continue;
		}
		while ((ch = getc(f)) != EOF) {
			if ((ch >= 32 && ch < 127) || ch == '\t') {
				if (n < min) {
					if (!n)
						start = off;
					buf[n++] = (char)ch;
					if (n == min) {
						if (radix)
							printf(radix == 'd' ? "%7lld " : radix == 'o' ? "%7llo " : "%7llx ", start);
						fwrite(buf, 1, n, stdout);
					}
				} else
					putchar(ch);
			} else {
				if (n >= min)
					putchar('\n');
				n = 0;
			}
			off++;
		}
		if (n >= min)
			putchar('\n');
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	return status;
}
