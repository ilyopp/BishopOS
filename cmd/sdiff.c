#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	size_t room = 8;
	char **args;
	int c, n = 0;
	for (c = 0; c < argc; c++)
		room += 2 * strlen(argv[c]);
	args = calloc(room, sizeof *args);
	if (!args) {
		perror("sdiff");
		return 2;
	}
	args[n++] = "diff";
	args[n++] = "-y";
	while ((c = getopt(argc, argv, "lstw:")) != -1) {
		switch (c) {
		case 'l': args[n++] = "--left-column"; break;
		case 's': args[n++] = "--suppress-common-lines"; break;
		case 't': args[n++] = "-t"; break;
		case 'w':
			args[n++] = "-W";
			args[n++] = optarg;
			break;
		default: goto usage;
		}
	}
	if (argc - optind != 2)
		goto usage;
	args[n++] = "--";
	args[n++] = argv[optind];
	args[n++] = argv[optind + 1];
	execvp("diff", args);
	perror("sdiff: diff");
	return 2;
usage:
	fprintf(stderr, "usage: sdiff [-lst] [-w WIDTH] FILE1 FILE2\n");
	return 2;
}
