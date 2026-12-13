#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static size_t width(const char *s)
{
	size_t w = 0;
	for (; *s; s++)
		if ((*s & 0xc0) != 0x80)
			w++;
	return w;
}

int main(int argc, char **argv)
{
	char ***rows = NULL, *line = NULL, *seps = " \t", *outsep = "  ";
	size_t cap = 0, nrows = 0, have = 0, *widths = NULL, ncols = 0, i, k;
	int c, table = 0;
	ssize_t n;
	while ((c = getopt(argc, argv, "ts:o:")) != -1)
		switch (c) {
		case 't': table = 1; break;
		case 's': seps = optarg; break;
		case 'o': outsep = optarg; break;
		default:
			fprintf(stderr, "usage: column -t [-s SEPS] [-o SEP] [FILE...]\n");
			return 1;
		}
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (!f) {
			perror(argv[optind]);
			return 1;
		}
		while ((n = getline(&line, &cap, f)) > 0) {
			char **cells = NULL, *tok, *save, *copy;
			size_t nc = 0;
			if (line[n - 1] == '\n')
				line[--n] = 0;
			if (!n)
				continue;
			if (!(copy = strdup(line)))
				goto oom;
			if (!table) {
				if (!(cells = calloc(2, sizeof *cells)))
					goto oom;
				cells[nc++] = copy;
			} else
				for (tok = strtok_r(copy, seps, &save); tok; tok = strtok_r(NULL, seps, &save)) {
					if (!(cells = realloc(cells, (nc + 2) * sizeof *cells)))
						goto oom;
					cells[nc++] = tok;
				}
			if (!cells)
				continue;
			cells[nc] = NULL;
			if (nrows == have && !(rows = realloc(rows, (have = have * 2 + 64) * sizeof *rows)))
				goto oom;
			rows[nrows++] = cells;
			if (nc > ncols) {
				if (!(widths = realloc(widths, nc * sizeof *widths)))
					goto oom;
				memset(widths + ncols, 0, (nc - ncols) * sizeof *widths);
				ncols = nc;
			}
			for (k = 0; k < nc; k++)
				if (width(cells[k]) > widths[k])
					widths[k] = width(cells[k]);
		}
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	for (i = 0; i < nrows; i++) {
		int done = 0;
		for (k = 0; k < ncols; k++) {
			const char *cell = done || !rows[i][k] ? "" : rows[i][k];
			done |= !*cell && !rows[i][k];
			fputs(cell, stdout);
			if (k + 1 < ncols) {
				size_t pad = widths[k] - width(cell);
				while (pad--)
					putchar(' ');
				fputs(outsep, stdout);
			}
		}
		putchar('\n');
	}
	return 0;
oom:
	perror("column");
	return 1;
}
