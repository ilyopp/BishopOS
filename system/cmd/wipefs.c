#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

static const struct sig {
	const char *type;
	long long off;
	int len;
	const char *magic;
} sigs[] = {
	{ "ext4", 0x438, 2, "\x53\xef" },
	{ "swap", 4086, 10, "SWAPSPACE2" },
	{ "vfat", 0x52, 8, "FAT32   " },
	{ "vfat", 0x36, 5, "FAT16" },
	{ "vfat", 0x36, 5, "FAT12" },
	{ "ntfs", 3, 8, "NTFS    " },
	{ "exfat", 3, 8, "EXFAT   " },
	{ "btrfs", 65536 + 64, 8, "_BHRfS_M" },
	{ "xfs", 0, 4, "XFSB" },
	{ "crypto_LUKS", 0, 6, "LUKS\xba\xbe" },
	{ "iso9660", 32769, 5, "CD001" },
	{ "gpt", 512, 8, "EFI PART" },
	{ "gpt", 4096, 8, "EFI PART" },
	{ "dos", 0x1fe, 2, "\x55\xaa" },
};

int main(int argc, char **argv)
{
	int c, all = 0, dry = 0, status = 0, i, fd;
	const char *only = NULL;
	while ((c = getopt(argc, argv, "ant:")) != -1)
		switch (c) {
		case 'a': all = 1; break;
		case 'n': dry = 1; break;
		case 't': only = optarg; break;
		default: goto usage;
		}
	if (optind >= argc)
		goto usage;
	for (; optind < argc; optind++) {
		const char *dev = argv[optind];
		int found = 0, header = 0, gpt = 0;
		unsigned long long size = 0;
		if ((fd = open(dev, (all && !dry ? O_RDWR : O_RDONLY) | O_CLOEXEC)) < 0) {
			fprintf(stderr, "wipefs: %s: %s\n", dev, strerror(errno));
			status = 1;
			continue;
		}
		if (ioctl(fd, 0x80081272, &size) < 0)
			size = (unsigned long long)lseek(fd, 0, SEEK_END);
		for (i = 0; i < (int)(sizeof sigs / sizeof *sigs); i++) {
			char buf[16];
			const struct sig *s = &sigs[i];
			int k;
			if (only && strcmp(only, s->type))
				continue;
			if (pread(fd, buf, s->len, s->off) != s->len || memcmp(buf, s->magic, s->len))
				continue;
			const char *type = !strcmp(s->type, "dos") && gpt ? "PMBR" : s->type;
			gpt |= !strcmp(s->type, "gpt");
			found++;
			if (!all) {
				char hdr[8];
				const char *base = strrchr(dev, '/') ? strrchr(dev, '/') + 1 : dev;
				if (!header++)
					printf("%-10s %-12s %s\n", "DEVICE", "OFFSET", "TYPE");
				printf("%-10s 0x%-10llx %s\n", base, s->off, type);
				if (!strcmp(s->type, "gpt") && size > 1024 && pread(fd, hdr, 8, (off_t)(size - 512)) == 8 &&
				    !memcmp(hdr, "EFI PART", 8))
					printf("%-10s 0x%-10llx %s\n", base, size - 512, "gpt");
				continue;
			}
			if (!dry) {
				memset(buf, 0, sizeof buf);
				if (pwrite(fd, buf, s->len, s->off) != s->len) {
					fprintf(stderr, "wipefs: %s: %s\n", dev, strerror(errno));
					status = 1;
					continue;
				}
			}
			printf("%s: %d bytes were erased at offset 0x%08llx (%s): ", dev, s->len, s->off, type);
			for (k = 0; k < s->len; k++)
				printf("%02x%s", (unsigned char)s->magic[k], k + 1 < s->len ? " " : "\n");
			if (!strcmp(s->type, "gpt") && size > 512 * 2) {
				char hdr[8];
				if (pread(fd, hdr, 8, (off_t)(size - 512)) == 8 && !memcmp(hdr, "EFI PART", 8) && !dry &&
				    pwrite(fd, "\0\0\0\0\0\0\0\0", 8, (off_t)(size - 512)) == 8)
					printf("%s: 8 bytes were erased at offset 0x%08llx (gpt): 45 46 49 20 50 41 52 54\n", dev,
					       size - 512);
			}
		}
		if (all && found && !dry) {
			fsync(fd);
			ioctl(fd, 0x125f, 0);
		}
		close(fd);
	}
	return status;
usage:
	fprintf(stderr, "usage: wipefs [-a] [-n] [-t TYPE] DEVICE...\n");
	return 1;
}
