#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

struct loop_info64 {
	uint64_t device, inode, rdevice, offset, sizelimit;
	uint32_t number, encrypt_type, encrypt_key_size, flags;
	char file_name[64], crypt_name[64];
	unsigned char encrypt_key[32];
	uint64_t init[2];
};

static void list(const char *only)
{
	DIR *d = opendir("/sys/block");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char path[300], file[4096];
		FILE *f;
		if (strncmp(e->d_name, "loop", 4) || (only && strcmp(only + 5, e->d_name)))
			continue;
		snprintf(path, sizeof path, "/sys/block/%s/loop/backing_file", e->d_name);
		if (!(f = fopen(path, "r")))
			continue;
		if (fgets(file, sizeof file, f)) {
			file[strcspn(file, "\n")] = 0;
			printf("/dev/%s: []: (%s)\n", e->d_name, file);
		}
		fclose(f);
	}
	if (d)
		closedir(d);
}

static int free_device(char *out, size_t n)
{
	int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC), num;
	if (ctl < 0)
		return -1;
	num = ioctl(ctl, 0x4C82, 0);
	close(ctl);
	if (num < 0)
		return -1;
	snprintf(out, n, "/dev/loop%d", num);
	return 0;
}

int main(int argc, char **argv)
{
	int c, find = 0, detach = 0, show = 0, partscan = 0, readonly = 0, dfd, ffd;
	long long offset = 0;
	char dev[64];
	const char *file;
	struct loop_info64 info;
	static const char *longs[][2] = { { "--show", "-s" },	  { "--find", "-f" },	   { "--detach", "-d" },
					  { "--all", "-a" },	  { "--partscan", "-P" }, { "--read-only", "-r" },
					  { "--offset", "-o" } };
	for (c = 1; c < argc && strcmp(argv[c], "--"); c++)
		for (size_t k = 0; k < sizeof longs / sizeof *longs; k++)
			if (!strcmp(argv[c], longs[k][0]))
				argv[c] = (char *)longs[k][1];
	while ((c = getopt(argc, argv, "fdaPro:s")) != -1)
		switch (c) {
		case 'f': find = 1; break;
		case 'd': detach = 1; break;
		case 'a': list(NULL); return 0;
		case 'P': partscan = 1; break;
		case 'r': readonly = 1; break;
		case 'o': offset = strtoll(optarg, NULL, 0); break;
		case 's': show = 1; break;
		default: goto usage;
		}
	if (detach) {
		int status = 0;
		if (optind >= argc)
			goto usage;
		for (; optind < argc; optind++) {
			if ((dfd = open(argv[optind], O_RDONLY | O_CLOEXEC)) < 0 || ioctl(dfd, 0x4C01, 0) < 0) {
				fprintf(stderr, "losetup: %s: %s\n", argv[optind], strerror(errno));
				status = 1;
			}
			if (dfd >= 0)
				close(dfd);
		}
		return status;
	}
	if (optind == argc && find) {
		if (free_device(dev, sizeof dev) < 0) {
			perror("losetup: no free loop device");
			return 1;
		}
		puts(dev);
		return 0;
	}
	if (optind == argc - 1 && !find && !strncmp(argv[optind], "/dev/", 5)) {
		list(argv[optind]);
		return 0;
	}
	if (find) {
		if (optind != argc - 1)
			goto usage;
		if (free_device(dev, sizeof dev) < 0) {
			perror("losetup: no free loop device");
			return 1;
		}
		file = argv[optind];
	} else {
		if (optind != argc - 2)
			goto usage;
		snprintf(dev, sizeof dev, "%s", argv[optind]);
		file = argv[optind + 1];
	}
	if ((ffd = open(file, (readonly ? O_RDONLY : O_RDWR) | O_CLOEXEC)) < 0 &&
	    (readonly || (ffd = open(file, O_RDONLY | O_CLOEXEC)) < 0)) {
		fprintf(stderr, "losetup: %s: %s\n", file, strerror(errno));
		return 1;
	}
	if ((dfd = open(dev, O_RDWR | O_CLOEXEC)) < 0 || ioctl(dfd, 0x4C00, ffd) < 0) {
		fprintf(stderr, "losetup: %s: %s\n", dev, strerror(errno));
		return 1;
	}
	memset(&info, 0, sizeof info);
	info.offset = (uint64_t)offset;
	info.flags = partscan ? 8 : 0;
	snprintf(info.file_name, sizeof info.file_name, "%s", file);
	if (ioctl(dfd, 0x4C04, &info) < 0) {
		fprintf(stderr, "losetup: %s: %s\n", dev, strerror(errno));
		ioctl(dfd, 0x4C01, 0);
		return 1;
	}
	if (show || find)
		puts(dev);
	return 0;
usage:
	fprintf(stderr, "usage: losetup [-a] | -f [-s] [-P] [-r] [-o OFFSET] FILE | [-P] DEVICE FILE | -d DEVICE...\n");
	return 1;
}
