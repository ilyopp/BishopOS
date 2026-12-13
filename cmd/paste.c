#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char delims[64] = "\t";
static size_t ndelims = 1;

static void unescape(const char *s)
{
	ndelims = 0;
	for (; *s && ndelims < sizeof delims; s++) {
		char ch = *s;
		if (ch == '\\' && s[1]) {
			s++;
			ch = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == '0' ? 0 : *s;
		}
		delims[ndelims++] = ch;
	}
	if (!ndelims) {
		delims[0] = 0;
		ndelims = 1;
	}
}

static void sep(size_t i)
{
	if (delims[i % ndelims])
		putchar(delims[i % ndelims]);
}

static void add(char **buf, size_t *cap, size_t *len, const char *s, size_t n)
{
	if (*len + n + 1 > *cap) {
		*cap = (*len + n + 1) * 2;
		if (!(*buf = realloc(*buf, *cap))) {
			perror("paste");
			exit(1);
		}
	}
	memcpy(*buf + *len, s, n);
	*len += n;
}

int main(int argc, char **argv)
{
	FILE *files[64];
	char *line = NULL, *out = NULL;
	size_t cap = 0, ocap = 0;
	ssize_t n;
	int c, serial = 0, nf = 0, i, open_count;
	while ((c = getopt(argc, argv, "d:s")) != -1)
		switch (c) {
		case 'd': unescape(optarg); break;
		case 's': serial = 1; break;
		default:
			fprintf(stderr, "usage: paste [-s] [-d LIST] [FILE...]\n");
			return 2;
		}
	if (optind == argc)
		argv[--optind] = "-";
	for (i = optind; i < argc && nf < 64; i++)
		if (!(files[nf++] = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin)) {
			perror(argv[i]);
			return 1;
		}
	if (serial) {
		for (i = 0; i < nf; i++) {
			size_t k = 0;
			int any = 0;
			while ((n = getline(&line, &cap, files[i])) > 0) {
				if (any)
					sep(k++);
				fwrite(line, 1, n - (line[n - 1] == '\n'), stdout);
				any = 1;
			}
			putchar('\n');
		}
		free(line);
		return 0;
	}
	for (;;) {
		size_t olen = 0;
		open_count = 0;
		for (i = 0; i < nf; i++) {
			if (i && delims[(i - 1) % ndelims])
				add(&out, &ocap, &olen, &delims[(i - 1) % ndelims], 1);
			if (files[i] && (n = getline(&line, &cap, files[i])) > 0) {
				add(&out, &ocap, &olen, line, n - (line[n - 1] == '\n'));
				open_count++;
			} else if (files[i]) {
				if (files[i] != stdin)
					fclose(files[i]);
				files[i] = NULL;
			}
		}
		if (!open_count)
			break;
		fwrite(out, 1, olen, stdout);
		putchar('\n');
	}
	free(out);
	free(line);
	return 0;
}
