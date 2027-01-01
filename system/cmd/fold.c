#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int c, width = 80, spaces = 0, bytes = 0, status = 0;
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((c = getopt(argc, argv, "w:sb")) != -1)
		switch (c) {
		case 'w': width = atoi(optarg); break;
		case 's': spaces = 1; break;
		case 'b': bytes = 1; break;
		default:
			fprintf(stderr, "usage: fold [-w WIDTH] [-s] [-b] [FILE...]\n");
			return 1;
		}
	if (width < 1)
		width = 1;
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (!f) {
			perror(argv[optind]);
			status = 1;
			continue;
		}
		while ((n = getline(&line, &cap, f)) > 0) {
			ssize_t start = 0, i, col = 0, lastsp = -1;
			for (i = 0; i < n; i++) {
				char ch = line[i];
				if (ch == '\n') {
					fwrite(line + start, 1, i - start + 1, stdout);
					start = i + 1;
					col = 0;
					lastsp = -1;
					continue;
				}
				if (!bytes && (ch & 0xc0) == 0x80)
					continue;
				col = bytes ? col + 1 : ch == '\t' ? (col / 8 + 1) * 8 : ch == '\b' ? (col ? col - 1 : 0) : ch == '\r' ? 0 : col + 1;
				if (col > width) {
					ssize_t cut = spaces && lastsp >= start ? lastsp + 1 : i;
					if (cut == start)
						cut = i == start ? i + 1 : i;
					fwrite(line + start, 1, cut - start, stdout);
					putchar('\n');
					start = cut;
					lastsp = -1;
					col = 0;
					i = start - 1;
					continue;
				}
				if (ch == ' ' || ch == '\t')
					lastsp = i;
			}
			fwrite(line + start, 1, n - start, stdout);
		}
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	free(line);
	return status;
}
