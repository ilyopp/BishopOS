#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/random.h>

static unsigned long long rnd(unsigned long long n)
{
	unsigned long long v, lim = ~0ULL - ~0ULL % n;
	do
		if (getrandom(&v, sizeof v, 0) != (ssize_t)sizeof v)
			v = (unsigned long long)rand();
	while (v >= lim);
	return v % n;
}

int main(int argc, char **argv)
{
	char **lines = NULL, *line = NULL, *range = NULL;
	size_t cap = 0, n = 0, have = 0, i;
	long long count = -1;
	int c, echo = 0, repeat = 0;
	ssize_t len;
	while ((c = getopt(argc, argv, "ei:n:r")) != -1)
		switch (c) {
		case 'e': echo = 1; break;
		case 'i': range = optarg; break;
		case 'n': count = atoll(optarg); break;
		case 'r': repeat = 1; break;
		default:
			fprintf(stderr, "usage: shuf [-n COUNT] [-r] [-e ARG... | -i LO-HI | FILE]\n");
			return 1;
		}
	if (range) {
		char *dash = strchr(range, '-');
		long long lo = atoll(range), hi = dash ? atoll(dash + 1) : -1, v;
		if (!dash || hi < lo || hi - lo > 100000000) {
			fprintf(stderr, "shuf: bad range %s\n", range);
			return 1;
		}
		for (v = lo; v <= hi; v++) {
			char buf[32];
			if (n == have && !(lines = realloc(lines, (have = have * 2 + 256) * sizeof *lines)))
				goto oom;
			snprintf(buf, sizeof buf, "%lld\n", v);
			if (!(lines[n++] = strdup(buf)))
				goto oom;
		}
	} else if (echo) {
		for (; optind < argc; optind++) {
			size_t l = strlen(argv[optind]);
			if (n == have && !(lines = realloc(lines, (have = have * 2 + 256) * sizeof *lines)))
				goto oom;
			if (!(lines[n] = malloc(l + 2)))
				goto oom;
			memcpy(lines[n], argv[optind], l);
			lines[n][l] = '\n';
			lines[n++][l + 1] = 0;
		}
	} else {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (!f) {
			perror(argv[optind]);
			return 1;
		}
		while ((len = getline(&line, &cap, f)) > 0) {
			if (n == have && !(lines = realloc(lines, (have = have * 2 + 256) * sizeof *lines)))
				goto oom;
			if (line[len - 1] != '\n') {
				char *l2 = malloc(len + 2);
				if (!l2)
					goto oom;
				memcpy(l2, line, len);
				l2[len] = '\n';
				l2[len + 1] = 0;
				lines[n++] = l2;
			} else if (!(lines[n++] = strdup(line)))
				goto oom;
		}
	}
	if (!n)
		return 0;
	if (repeat) {
		for (long long k = 0; count < 0 || k < count; k++)
			if (fputs(lines[rnd(n)], stdout) < 0)
				break;
		return 0;
	}
	for (i = n - 1; i > 0; i--) {
		size_t j = rnd(i + 1);
		char *t = lines[i];
		lines[i] = lines[j];
		lines[j] = t;
	}
	for (i = 0; i < n && (count < 0 || (long long)i < count); i++)
		fputs(lines[i], stdout);
	return 0;
oom:
	perror("shuf");
	return 1;
}
