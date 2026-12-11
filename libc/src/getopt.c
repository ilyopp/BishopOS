#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

char *optarg;
int optind = 1, opterr = 1, optopt;
static int pos, permuted;

static void permute(int argc, char **argv, const char *opts)
{
	char **ops = malloc(argc * sizeof *ops);
	int i, j, n = 0, k = 1;
	const char *p;
	if (!ops)
		return;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--")) {
			argv[k++] = argv[i++];
			break;
		}
		if (argv[i][0] != '-' || !argv[i][1]) {
			ops[n++] = argv[i];
			continue;
		}
		argv[k++] = argv[i];
		for (j = 1; argv[i][j]; j++) {
			p = strchr(opts, argv[i][j]);
			if (p && argv[i][j] != ':' && p[1] == ':') {
				if (!argv[i][j + 1] && i + 1 < argc)
					argv[k++] = argv[++i];
				break;
			}
		}
	}
	for (j = 0; j < n; j++)
		argv[k + j] = ops[j];
	free(ops);
}

int getopt(int argc, char *const argv[], const char *opts)
{
	const char *arg, *p;
	int c;
	if (optind == 0) {
		optind = 1;
		pos = permuted = 0;
	}
	if (!permuted && optind == 1 && !pos) {
		permuted = 1;
		if (*opts == '+')
			opts++;
		else if (!getenv("POSIXLY_CORRECT"))
			permute(argc, (char **)argv, opts);
	}
	if (*opts == '+')
		opts++;
	if (optind >= argc || !argv[optind])
		return -1;
	arg = argv[optind];
	if (!pos) {
		if (arg[0] != '-' || !arg[1])
			return -1;
		if (!strcmp(arg, "--")) {
			optind++;
			return -1;
		}
		if (arg[1] == '-') {
			optind++;
			optopt = 0;
			if (opterr)
				dprintf(2, "%s: unrecognized option '%s'\n", argv[0], arg);
			return '?';
		}
		pos = 1;
	}
	c = arg[pos++];
	p = c == ':' ? NULL : strchr(opts, c);
	if (!arg[pos]) {
		optind++;
		pos = 0;
	}
	if (!p) {
		optopt = c;
		if (opterr && *opts != ':')
			dprintf(2, "%s: invalid option -- '%c'\n", argv[0], c);
		return '?';
	}
	if (p[1] == ':') {
		if (pos) {
			optarg = (char *)arg + pos;
			optind++;
			pos = 0;
		} else if (optind < argc) {
			optarg = argv[optind++];
		} else {
			optopt = c;
			if (*opts == ':')
				return ':';
			if (opterr)
				dprintf(2, "%s: option requires an argument -- '%c'\n", argv[0], c);
			return '?';
		}
	}
	return c;
}
