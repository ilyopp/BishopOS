#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void rev(FILE *f)
{
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, f)) > 0) {
		ssize_t i, end = n, s, k;
		int nl = line[n - 1] == '\n';
		end -= nl;
		for (i = end - 1; i >= 0; i = s - 1) {
			for (s = i; s > 0 && (line[s] & 0xc0) == 0x80; s--)
				;
			for (k = s; k <= i; k++)
				putchar(line[k]);
		}
		if (nl)
			putchar('\n');
	}
	free(line);
}

int main(int argc, char **argv)
{
	int i, status = 0;
	if (argc < 2)
		rev(stdin);
	for (i = 1; i < argc; i++) {
		FILE *f = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
		if (!f) {
			perror(argv[i]);
			status = 1;
			continue;
		}
		rev(f);
		if (f != stdin)
			fclose(f);
	}
	return status;
}
