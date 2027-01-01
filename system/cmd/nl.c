#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *sep = "\t";
	char style = 't', *line = NULL;
	size_t cap = 0;
	ssize_t n;
	long num = 1, inc = 1;
	int c, width = 6, status = 0;
	while ((c = getopt(argc, argv, "b:s:w:v:i:")) != -1)
		switch (c) {
		case 'b':
			if (strcmp(optarg, "a") && strcmp(optarg, "t") && strcmp(optarg, "n"))
				goto usage;
			style = *optarg;
			break;
		case 's': sep = optarg; break;
		case 'w': width = atoi(optarg); break;
		case 'v': num = atol(optarg); break;
		case 'i': inc = atol(optarg); break;
		default: goto usage;
		}
	do {
		FILE *f = optind < argc && strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (!f) {
			perror(argv[optind]);
			status = 1;
			continue;
		}
		while ((n = getline(&line, &cap, f)) > 0) {
			if (style == 'a' || (style == 't' && !(n == 1 && line[0] == '\n'))) {
				printf("%*ld%s", width, num, sep);
				num += inc;
			} else
				printf("%*s", width + (int)strlen(sep), "");
			fwrite(line, 1, n, stdout);
		}
		if (f != stdin)
			fclose(f);
	} while (++optind < argc);
	free(line);
	return status;
usage:
	fprintf(stderr, "usage: nl [-b a|t|n] [-s SEP] [-w WIDTH] [-v START] [-i STEP] [FILE...]\n");
	return 2;
}
