#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int un = !strcmp(me, "unexpand"), c, tab = 8, initial = un, status = 0;
	while ((c = getopt(argc, argv, "t:ai")) != -1)
		switch (c) {
		case 't': tab = atoi(optarg); if (un) initial = 0; break;
		case 'a': initial = 0; break;
		case 'i': initial = 1; break;
		default:
			fprintf(stderr, "usage: %s [-t N] [-a] [-i] [FILE...]\n", me);
			return 1;
		}
	if (tab < 1)
		tab = 8;
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		long col = 0, pending = 0;
		int ch, lead = 1;
		if (!f) {
			perror(argv[optind]);
			status = 1;
			continue;
		}
		while ((ch = getc(f)) != EOF) {
			if (!un) {
				if (ch == '\t' && (!initial || lead)) {
					do
						putchar(' ');
					while (++col % tab);
					continue;
				}
				if (ch != ' ' && ch != '\t')
					lead = 0;
				putchar(ch);
				col = ch == '\n' ? (lead = 1, 0) : ch == '\b' ? (col ? col - 1 : 0) : col + 1;
				continue;
			}
			if (ch == ' ' && (!initial || lead)) {
				pending++;
				col++;
				if (col % tab == 0) {
					putchar(pending > 1 ? '\t' : ' ');
					pending = 0;
				}
				continue;
			}
			if (ch == '\t' && (!initial || lead)) {
				putchar('\t');
				pending = 0;
				col = (col / tab + 1) * tab;
				continue;
			}
			for (; pending; pending--)
				putchar(' ');
			if (ch != ' ' && ch != '\t')
				lead = 0;
			putchar(ch);
			col = ch == '\n' ? (lead = 1, 0) : col + 1;
		}
		for (; pending; pending--)
			putchar(' ');
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	return status;
}
