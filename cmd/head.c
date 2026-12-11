#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static long count = 10;
static int bytes, all_but;

static int parse(const char *s, long *out)
{
	char *end;
	long mul = 1;
	if (*s == '-') {
		all_but = 1;
		s++;
	}
	if (*s < '0' || *s > '9')
		return -1;
	*out = strtol(s, &end, 10);
	if (*end == 'b')
		mul = 512, end++;
	else if (*end == 'K' || *end == 'k')
		mul = 1024, end++;
	else if (*end == 'M')
		mul = 1024 * 1024, end++;
	else if (*end == 'G')
		mul = 1024L * 1024 * 1024, end++;
	if (*end)
		return -1;
	*out *= mul;
	return 0;
}

static void head(FILE *f)
{
	char *line = NULL, **ring;
	size_t size = 0, *sizes;
	ssize_t *lens;
	ssize_t n;
	long i = 0;
	int c;
	if (bytes && !all_but) {
		while (i++ < count && (c = fgetc(f)) != EOF)
			putchar(c);
	} else if (bytes) {
		char *buf = NULL;
		size_t len = 0, cap = 0;
		while ((c = fgetc(f)) != EOF) {
			if (len == cap) {
				cap = cap ? cap * 2 : 65536;
				buf = realloc(buf, cap);
				if (!buf) {
					dprintf(2, "head: memory exhausted\n");
					exit(1);
				}
			}
			buf[len++] = c;
		}
		if ((long)len > count)
			fwrite(buf, 1, len - count, stdout);
		free(buf);
	} else if (!all_but) {
		while (i++ < count && (n = getline(&line, &size, f)) > 0)
			fwrite(line, 1, n, stdout);
	} else if (count == 0) {
		while ((n = getline(&line, &size, f)) > 0)
			fwrite(line, 1, n, stdout);
	} else {
		ring = calloc(count, sizeof *ring);
		sizes = calloc(count, sizeof *sizes);
		lens = calloc(count, sizeof *lens);
		if (!ring || !sizes || !lens) {
			dprintf(2, "head: memory exhausted\n");
			exit(1);
		}
		for (i = 0; (n = getline(&line, &size, f)) > 0; i++) {
			char *t = ring[i % count];
			size_t ts = sizes[i % count];
			if (i >= count)
				fwrite(t, 1, lens[i % count], stdout);
			ring[i % count] = line;
			sizes[i % count] = size;
			lens[i % count] = n;
			line = t;
			size = ts;
		}
		for (i = 0; i < count; i++)
			free(ring[i]);
		free(ring);
		free(sizes);
		free(lens);
	}
	free(line);
}

int main(int argc, char **argv)
{
	FILE *f;
	int c, i, ret = 0, verbose = 0, quiet = 0, nfiles;
	const char *name;
	char legacy[64];
	argv[0] = "head";
	if (argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9') {
		snprintf(legacy, sizeof legacy, "-n%s", argv[1] + 1);
		argv[1] = legacy;
	}
	while ((c = getopt(argc, argv, "n:c:qv")) != -1) {
		switch (c) {
		case 'n': case 'c':
			bytes = c == 'c';
			all_but = 0;
			if (parse(optarg, &count) < 0) {
				dprintf(2, "head: invalid number of %s: '%s'\n", bytes ? "bytes" : "lines", optarg);
				return 1;
			}
			break;
		case 'q': quiet = 1; verbose = 0; break;
		case 'v': verbose = 1; quiet = 0; break;
		default:
			dprintf(2, "Try 'head --help' for more information.\n");
			return 1;
		}
	}
	nfiles = argc - optind;
	if (!nfiles) {
		if (verbose)
			printf("==> 'standard input' <==\n");
		head(stdin);
		return 0;
	}
	for (i = optind; i < argc; i++) {
		name = argv[i];
		f = strcmp(name, "-") ? fopen(name, "r") : stdin;
		if (!f) {
			dprintf(2, "head: cannot open '%s' for reading: %s\n", name, strerror(errno));
			ret = 1;
			continue;
		}
		if ((nfiles > 1 && !quiet) || verbose)
			printf("%s==> %s <==\n", i > optind ? "\n" : "", f == stdin ? "'standard input'" : name);
		head(f);
		if (ferror(f)) {
			fflush(stdout);
			dprintf(2, "head: error reading '%s': %s\n", name, strerror(errno));
			ret = 1;
		}
		if (f != stdin)
			fclose(f);
	}
	return ret;
}
