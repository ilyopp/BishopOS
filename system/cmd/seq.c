#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int decimals(const char *s)
{
	const char *d = strchr(s, '.');
	return d ? (int)strspn(d + 1, "0123456789") : 0;
}

static int number(const char *s, double *v)
{
	char *end;
	*v = strtod(s, &end);
	return *s && !*end;
}

int main(int argc, char **argv)
{
	double first = 1, step = 1, last, v;
	const char *sep = "\n", *fmt = NULL;
	char f[32];
	int c, width = 0, prec, i;
	long long k;
	while (optind < argc && argv[optind][0] == '-' && (argv[optind][1] < '0' || argv[optind][1] > '9') &&
	       argv[optind][1] != '.' && (c = getopt(argc, argv, "+s:f:w")) != -1)
		switch (c) {
		case 's': sep = optarg; break;
		case 'f': fmt = optarg; break;
		case 'w': width = 1; break;
		default: goto usage;
		}
	argc -= optind;
	argv += optind;
	if (argc < 1 || argc > 3 || !number(argv[argc - 1], &last) || (argc > 1 && !number(argv[0], &first)) ||
	    (argc == 3 && (!number(argv[1], &step) || step == 0)))
		goto usage;
	prec = 0;
	for (i = 0; i < argc - 1; i++)
		if (decimals(argv[i]) > prec)
			prec = decimals(argv[i]);
	if (!fmt) {
		int w = 0;
		if (width) {
			char a[64], b[64];
			w = snprintf(a, sizeof a, "%.*f", prec, first);
			if (snprintf(b, sizeof b, "%.*f", prec, last) > w)
				w = (int)strlen(b);
		}
		snprintf(f, sizeof f, "%%%s%d.%df", width ? "0" : "", w, prec);
		fmt = f;
	}
	for (k = 0;; k++) {
		v = first + k * step;
		if ((step > 0 && v > last + 1e-9) || (step < 0 && v < last - 1e-9))
			break;
		if (k)
			fputs(sep, stdout);
		printf(fmt, v);
	}
	if (k)
		putchar('\n');
	return 0;
usage:
	fprintf(stderr, "usage: seq [-s SEP] [-f FORMAT] [-w] [FIRST [STEP]] LAST\n");
	return 2;
}
