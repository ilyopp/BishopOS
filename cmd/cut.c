#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct range {
	long lo, hi;
} ranges[256];
static int nranges, complement, only_delim;
static char mode, delim = '\t';
static const char *outdelim;

static int wanted(long i)
{
	int k;
	for (k = 0; k < nranges; k++)
		if (i >= ranges[k].lo && i <= ranges[k].hi)
			return !complement;
	return complement;
}

static int parse(char *list)
{
	char *tok, *save, *dash, *end;
	for (tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		if (nranges == 256)
			return -1;
		dash = strchr(tok, '-');
		ranges[nranges].lo = dash == tok ? 1 : strtol(tok, &end, 10);
		if (dash != tok && (end == tok || (dash ? end != dash : *end)))
			return -1;
		if (!dash)
			ranges[nranges].hi = ranges[nranges].lo;
		else if (!dash[1])
			ranges[nranges].hi = 0x7fffffffL;
		else {
			ranges[nranges].hi = strtol(dash + 1, &end, 10);
			if (*end || end == dash + 1)
				return -1;
		}
		if (ranges[nranges].lo < 1 || ranges[nranges].hi < ranges[nranges].lo)
			return -1;
		nranges++;
	}
	return nranges ? 0 : -1;
}

static void line(char *s, size_t n)
{
	long field = 1;
	size_t i, start = 0;
	int first = 1;
	if (mode != 'f') {
		for (i = 0; i < n; i++)
			if (wanted((long)i + 1))
				putchar(s[i]);
		putchar('\n');
		return;
	}
	if (!memchr(s, delim, n)) {
		if (!only_delim) {
			fwrite(s, 1, n, stdout);
			putchar('\n');
		}
		return;
	}
	for (i = 0; i <= n; i++)
		if (i == n || s[i] == delim) {
			if (wanted(field)) {
				if (!first) {
					if (outdelim)
						fputs(outdelim, stdout);
					else
						putchar(delim);
				}
				fwrite(s + start, 1, i - start, stdout);
				first = 0;
			}
			field++;
			start = i + 1;
		}
	putchar('\n');
}

int main(int argc, char **argv)
{
	char *buf = NULL, *list = NULL;
	size_t cap = 0;
	ssize_t n;
	int c, k, status = 0;
	for (c = k = 1; c < argc; c++)
		if (!strcmp(argv[c], "--complement"))
			complement = 1;
		else if (!strncmp(argv[c], "--output-delimiter=", 19))
			outdelim = argv[c] + 19;
		else
			argv[k++] = argv[c];
	argc = k;
	argv[argc] = NULL;
	while ((c = getopt(argc, argv, "b:c:f:d:s")) != -1)
		switch (c) {
		case 'b':
		case 'c':
		case 'f':
			if (mode)
				goto usage;
			mode = c;
			list = optarg;
			break;
		case 'd':
			if (strlen(optarg) > 1)
				goto usage;
			delim = *optarg;
			break;
		case 's': only_delim = 1; break;
		default: goto usage;
		}
	if (!mode || parse(list) < 0)
		goto usage;
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (!f) {
			perror(argv[optind]);
			status = 1;
			continue;
		}
		while ((n = getline(&buf, &cap, f)) > 0)
			line(buf, n - (buf[n - 1] == '\n'));
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	free(buf);
	return status;
usage:
	fprintf(stderr, "usage: cut -b LIST | -c LIST | -f LIST [-d DELIM] [-s] [--complement] [--output-delimiter=S] [FILE...]\n");
	return 2;
}
