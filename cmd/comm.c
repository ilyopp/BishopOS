#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int show[4] = { 0, 1, 1, 1 };

static void put(int col, const char *s)
{
	int i;
	if (!show[col])
		return;
	for (i = 1; i < col; i++)
		if (show[i])
			putchar('\t');
	puts(s);
}

static char *next(FILE *f, char **buf, size_t *cap)
{
	ssize_t n = getline(buf, cap, f);
	if (n <= 0)
		return NULL;
	if ((*buf)[n - 1] == '\n')
		(*buf)[n - 1] = 0;
	return *buf;
}

int main(int argc, char **argv)
{
	FILE *a, *b;
	char *la = NULL, *lb = NULL, *pa, *pb;
	size_t ca = 0, cb = 0;
	int i = 1;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (const char *o = argv[i] + 1; *o; o++)
			if (*o >= '1' && *o <= '3')
				show[*o - '0'] = 0;
			else
				goto usage;
	if (argc - i != 2)
		goto usage;
	a = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
	b = strcmp(argv[i + 1], "-") ? fopen(argv[i + 1], "r") : stdin;
	if (!a || !b) {
		perror(!a ? argv[i] : argv[i + 1]);
		return 1;
	}
	pa = next(a, &la, &ca);
	pb = next(b, &lb, &cb);
	while (pa || pb) {
		int c = !pa ? 1 : !pb ? -1 : strcmp(pa, pb);
		if (c < 0) {
			put(1, pa);
			pa = next(a, &la, &ca);
		} else if (c > 0) {
			put(2, pb);
			pb = next(b, &lb, &cb);
		} else {
			put(3, pa);
			pa = next(a, &la, &ca);
			pb = next(b, &lb, &cb);
		}
	}
	return 0;
usage:
	fprintf(stderr, "usage: comm [-123] FILE1 FILE2\n");
	return 1;
}
