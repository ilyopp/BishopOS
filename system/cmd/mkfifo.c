#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int c, status = 0, node = !strcmp(me, "mknod");
	mode_t mode = 0666;
	char *end;
	while ((c = getopt(argc, argv, "m:")) != -1) {
		if (c != 'm')
			goto usage;
		mode = (mode_t)strtol(optarg, &end, 8);
		if (*end || mode > 07777)
			goto usage;
		umask(0);
	}
	if (optind >= argc)
		goto usage;
	if (node) {
		char t;
		dev_t dev = 0;
		if (optind + 2 > argc)
			goto usage;
		t = argv[optind + 1][0];
		if (t == 'p' && optind + 2 == argc)
			mode |= S_IFIFO;
		else if ((t == 'b' || t == 'c' || t == 'u') && optind + 4 == argc) {
			mode |= t == 'b' ? S_IFBLK : S_IFCHR;
			dev = makedev(strtoul(argv[optind + 2], NULL, 0), strtoul(argv[optind + 3], NULL, 0));
		} else
			goto usage;
		if (mknod(argv[optind], mode, dev) < 0) {
			fprintf(stderr, "mknod: %s: %s\n", argv[optind], strerror(errno));
			return 1;
		}
		return 0;
	}
	for (; optind < argc; optind++)
		if (mkfifo(argv[optind], mode) < 0) {
			fprintf(stderr, "mkfifo: %s: %s\n", argv[optind], strerror(errno));
			status = 1;
		}
	return status;
usage:
	fprintf(stderr, node ? "usage: mknod [-m MODE] NAME p | NAME b|c MAJOR MINOR\n" : "usage: mkfifo [-m MODE] NAME...\n");
	return 1;
}
