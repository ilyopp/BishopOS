#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define BLKROSET     0x125d
#define BLKROGET     0x125e
#define BLKRRPART    0x125f
#define BLKFLSBUF    0x1261
#define BLKRASET     0x1262
#define BLKRAGET     0x1263
#define BLKSSZGET    0x1268
#define BLKBSZGET    0x80081270
#define BLKGETSIZE64 0x80081272
#define BLKPBSZGET   0x127b
#define BLKIOMIN     0x1278
#define BLKIOOPT     0x1279
#define BLKDISCARDZEROES 0x127c

static int report_header;

static int run(const char *op, const char *arg, const char *dev)
{
	int fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC), v = 0, r = 0;
	unsigned long long size = 0;
	long l = 0;
	if (fd < 0) {
		fprintf(stderr, "blockdev: cannot open %s: %s\n", dev, strerror(errno));
		return 1;
	}
	if (!strcmp(op, "--getsize64") && !(r = ioctl(fd, BLKGETSIZE64, &size)))
		printf("%llu\n", size);
	else if ((!strcmp(op, "--getsz") || !strcmp(op, "--getsize")) && !(r = ioctl(fd, BLKGETSIZE64, &size)))
		printf("%llu\n", size / 512);
	else if (!strcmp(op, "--getss") && !(r = ioctl(fd, BLKSSZGET, &v)))
		printf("%d\n", v);
	else if (!strcmp(op, "--getpbsz") && !(r = ioctl(fd, BLKPBSZGET, &v)))
		printf("%d\n", v);
	else if (!strcmp(op, "--getbsz") && !(r = ioctl(fd, BLKBSZGET, &v)))
		printf("%d\n", v);
	else if (!strcmp(op, "--getiomin") && !(r = ioctl(fd, BLKIOMIN, &v)))
		printf("%d\n", v);
	else if (!strcmp(op, "--getioopt") && !(r = ioctl(fd, BLKIOOPT, &v)))
		printf("%d\n", v);
	else if (!strcmp(op, "--getro") && !(r = ioctl(fd, BLKROGET, &v)))
		printf("%d\n", v);
	else if ((!strcmp(op, "--getra") || !strcmp(op, "--getfra")) && !(r = ioctl(fd, BLKRAGET, &l)))
		printf("%ld\n", l);
	else if (!strcmp(op, "--setro") || !strcmp(op, "--setrw")) {
		v = op[5] == 'o';
		r = ioctl(fd, BLKROSET, &v);
	} else if (!strcmp(op, "--setra") || !strcmp(op, "--setfra"))
		r = ioctl(fd, BLKRASET, strtoul(arg, NULL, 10));
	else if (!strcmp(op, "--rereadpt"))
		r = ioctl(fd, BLKRRPART, 0);
	else if (!strcmp(op, "--flushbufs"))
		r = ioctl(fd, BLKFLSBUF, 0);
	else if (!strcmp(op, "--report")) {
		int ro = 0, ss = 0, bsz = 0;
		long ra = 0;
		if (!report_header++)
			printf("RO    RA   SSZ   BSZ        StartSec            Size   Device\n");
		ioctl(fd, BLKROGET, &ro);
		ioctl(fd, BLKRAGET, &ra);
		ioctl(fd, BLKSSZGET, &ss);
		ioctl(fd, BLKBSZGET, &bsz);
		r = ioctl(fd, BLKGETSIZE64, &size);
		{
			char path[256];
			unsigned long long start = 0;
			const char *base = strrchr(dev, '/') ? strrchr(dev, '/') + 1 : dev;
			FILE *f;
			snprintf(path, sizeof path, "/sys/class/block/%s/start", base);
			if ((f = fopen(path, "r"))) {
				char line[64];
				if (fgets(line, sizeof line, f))
					start = strtoull(line, NULL, 10);
				fclose(f);
			}
			if (!r)
				printf("%s %5ld %5d %5d %15llu %15llu   %s\n", ro ? "ro" : "rw", ra, ss, bsz, start, size, dev);
		}
	} else {
		close(fd);
		fprintf(stderr, "blockdev: unknown command %s\n", op);
		return 2;
	}
	if (r < 0)
		fprintf(stderr, "blockdev: ioctl error on %s: %s\n", dev, strerror(errno));
	close(fd);
	return r < 0;
}

int main(int argc, char **argv)
{
	int i, j, status = 0, first_dev = 1;
	if (argc < 3 && !(argc == 2 && !strcmp(argv[1], "--report"))) {
		fprintf(stderr, "usage: blockdev --getsize64|--getsz|--getss|--getpbsz|--getbsz|--getro|--getra|--setro|--setrw|\n"
				"                --setra N|--rereadpt|--flushbufs|--report DEVICE...\n");
		return 2;
	}
	while (first_dev < argc && argv[first_dev][0] == '-')
		first_dev += !strcmp(argv[first_dev], "--setra") || !strcmp(argv[first_dev], "--setfra") ? 2 : 1;
	if (first_dev >= argc) {
		fprintf(stderr, "blockdev: no device specified\n");
		return 2;
	}
	for (j = first_dev; j < argc; j++)
		for (i = 1; i < first_dev; i++) {
			const char *arg = !strcmp(argv[i], "--setra") || !strcmp(argv[i], "--setfra") ? argv[++i] : NULL;
			status |= run(argv[arg ? i - 1 : i], arg, argv[j]);
		}
	return status;
}
