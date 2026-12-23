#include <blkid.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void trim(char *s, const unsigned char *src, size_t n)
{
	memcpy(s, src, n);
	s[n] = 0;
	while (n && (s[n - 1] == ' ' || !s[n - 1]))
		s[--n] = 0;
}

static void guid(char *out, const unsigned char *u)
{
	int i;
	*out = 0;
	for (i = 0; i < 16; i++)
		sprintf(out + strlen(out), "%02x%s", u[i], i == 3 || i == 5 || i == 7 || i == 9 ? "-" : "");
}

int blk_probe(const char *dev, char type[8], char label[64], char uuid[40])
{
	unsigned char b[4096];
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	*type = *label = *uuid = 0;
	if (fd < 0)
		return -1;
	n = pread(fd, b, sizeof b, 0);
	close(fd);
	if (n != (ssize_t)sizeof b)
		return -1;
	if (b[1024 + 56] == 0x53 && b[1024 + 57] == 0xef) {
		unsigned compat = b[1024 + 92] | b[1024 + 93] << 8, incompat = b[1024 + 96] | b[1024 + 97] << 8;
		strcpy(type, incompat & 0x40 ? "ext4" : compat & 4 ? "ext3" : "ext2");
		trim(label, b + 1024 + 120, 16);
		guid(uuid, b + 1024 + 104);
		return 0;
	}
	if (!memcmp(b + 4096 - 10, "SWAPSPACE2", 10)) {
		strcpy(type, "swap");
		trim(label, b + 1052, 16);
		guid(uuid, b + 1036);
		return 0;
	}
	if (b[510] == 0x55 && b[511] == 0xaa && !memcmp(b + 82, "FAT32   ", 8)) {
		strcpy(type, "vfat");
		trim(label, b + 71, 11);
		sprintf(uuid, "%02X%02X-%02X%02X", b[70], b[69], b[68], b[67]);
		return 0;
	}
	if (b[510] == 0x55 && b[511] == 0xaa && !memcmp(b + 54, "FAT1", 4)) {
		strcpy(type, "vfat");
		trim(label, b + 43, 11);
		sprintf(uuid, "%02X%02X-%02X%02X", b[42], b[41], b[40], b[39]);
		return 0;
	}
	if (!memcmp(b + 3, "NTFS    ", 8)) {
		strcpy(type, "ntfs");
		sprintf(uuid, "%02X%02X%02X%02X%02X%02X%02X%02X", b[79], b[78], b[77], b[76], b[75], b[74], b[73], b[72]);
		return 0;
	}
	if (!memcmp(b + 3, "EXFAT   ", 8)) {
		strcpy(type, "exfat");
		sprintf(uuid, "%02X%02X-%02X%02X", b[103], b[102], b[101], b[100]);
		return 0;
	}
	fd = open(dev, O_RDONLY | O_CLOEXEC);
	n = fd < 0 ? -1 : pread(fd, b, 1024, 65536);
	if (fd >= 0)
		close(fd);
	if (n == 1024 && !memcmp(b + 64, "_BHRfS_M", 8)) {
		strcpy(type, "btrfs");
		trim(label, b + 299, 63);
		guid(uuid, b + 32);
		return 0;
	}
	fd = open(dev, O_RDONLY | O_CLOEXEC);
	n = fd < 0 ? -1 : pread(fd, b, 512, 0);
	if (fd >= 0)
		close(fd);
	if (n != 512)
		return -1;
	if (!memcmp(b, "XFSB", 4)) {
		strcpy(type, "xfs");
		trim(label, b + 108, 12);
		guid(uuid, b + 32);
		return 0;
	}
	if (!memcmp(b, "LUKS\xba\xbe", 6)) {
		strcpy(type, "luks");
		trim(uuid, b + 168, 36);
		return 0;
	}
	fd = open(dev, O_RDONLY | O_CLOEXEC);
	n = fd < 0 ? -1 : pread(fd, b, 1024, 32768);
	if (fd >= 0)
		close(fd);
	if (n == 1024 && !memcmp(b, "\1CD001", 6)) {
		const unsigned char *t = b + (b[830] > '0' ? 830 : 813);
		strcpy(type, "iso9660");
		trim(label, b + 40, 32);
		sprintf(uuid, "%.4s-%.2s-%.2s-%.2s-%.2s-%.2s-%.2s", t, t + 4, t + 6, t + 8, t + 10, t + 12, t + 14);
		return 0;
	}
	return -1;
}
