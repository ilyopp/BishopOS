#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "bishop-boot: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static unsigned char *slurp(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY);
	unsigned char *buf = NULL;
	size_t cap = 0;
	ssize_t n;
	*len = 0;
	if (fd < 0)
		die("%s: %s", path, strerror(errno));
	for (;;) {
		if (*len == cap && !(buf = realloc(buf, cap = cap * 2 + 65536)))
			die("out of memory");
		if ((n = read(fd, buf + *len, cap - *len)) <= 0)
			break;
		*len += n;
	}
	close(fd);
	if (n < 0)
		die("%s: %s", path, strerror(errno));
	return buf;
}

static void at(int fd, uint64_t lba, void *buf, size_t len, int wr)
{
	ssize_t n = wr ? pwrite(fd, buf, len, lba * 512) : pread(fd, buf, len, lba * 512);
	if (n != (ssize_t)len)
		die("cannot %s sector %llu: %s", wr ? "write" : "read", (unsigned long long)lba, n < 0 ? strerror(errno) : "short");
}

static uint64_t le(const unsigned char *p, int n)
{
	uint64_t v = 0;
	while (n--)
		v = v << 8 | p[n];
	return v;
}

static void put(unsigned char *p, uint64_t v, int n)
{
	while (n--) {
		*p++ = v;
		v >>= 8;
	}
}

static int bios(const char *dev, const char *dir)
{
	char path[4096];
	unsigned char mbr[512], hdr[512], *code, *stage, *old, *ents;
	size_t clen, slen, i;
	uint64_t start, end, low = UINT64_MAX, count;
	int fd;
	snprintf(path, sizeof path, "%s/mbr.bin", dir);
	code = slurp(path, &clen);
	snprintf(path, sizeof path, "%s/bios.bin", dir);
	stage = slurp(path, &slen);
	if (clen != 440 || slen < 16 || memcmp(stage + 2, "BISHOPBOOT", 10))
		die("%s: not the Bishop boot files", dir);
	if ((fd = open(dev, O_RDWR)) < 0)
		die("%s: %s", dev, strerror(errno));
	at(fd, 0, mbr, 512, 0);
	if (mbr[510] != 0x55 || mbr[511] != 0xaa)
		die("%s: no partition table", dev);
	if (mbr[450] == 0xee) {
		uint64_t elba, n, esz;
		at(fd, 1, hdr, 512, 0);
		if (memcmp(hdr, "EFI PART", 8))
			die("%s: the GPT header is missing", dev);
		elba = le(hdr + 72, 8);
		n = le(hdr + 80, 4);
		esz = le(hdr + 84, 4);
		if (esz < 128 || esz > 4096 || n > 1024)
			die("%s: unusual GPT", dev);
		start = elba + (n * esz + 511) / 512;
		if (!(ents = malloc(n * esz)))
			die("out of memory");
		at(fd, elba, ents, n * esz, 0);
		for (i = 0; i < n; i++) {
			unsigned char *e = ents + i * esz;
			uint64_t s = le(e + 32, 8);
			int used = 0, k;
			for (k = 0; k < 16; k++)
				used |= e[k];
			if (used && s < low)
				low = s;
		}
		free(ents);
	} else {
		start = 1;
		for (i = 0; i < 4; i++) {
			unsigned char *p = mbr + 446 + 16 * i;
			uint64_t s = le(p + 8, 4);
			if (p[4] && p[4] != 0xcd && s < low)
				low = s;
		}
	}
	count = (slen + 511) / 512;
	end = start + count;
	if (end > low)
		die("%s: no room before the first partition (%llu sectors needed from %llu)", dev, (unsigned long long)count,
		    (unsigned long long)start);
	if (!(old = calloc(count, 512)))
		die("out of memory");
	at(fd, start, old, count * 512, 0);
	if (memcmp(old + 2, "BISHOPBOOT", 10))
		for (i = 0; i < count * 512; i++)
			if (old[i])
				die("%s: sectors %llu to %llu are in use by something else", dev, (unsigned long long)start,
				    (unsigned long long)end - 1);
	memset(old, 0, count * 512);
	memcpy(old, stage, slen);
	at(fd, start, old, count * 512, 1);
	memcpy(mbr, code, 440);
	put(mbr + 0x1a2, count, 2);
	put(mbr + 0x1a8, start, 8);
	at(fd, 0, mbr, 512, 1);
	if (fsync(fd) < 0 && errno != EINVAL)
		die("%s: %s", dev, strerror(errno));
	close(fd);
	printf("%s: BIOS boot code written (sectors %llu to %llu)\n", dev, (unsigned long long)start, (unsigned long long)end - 1);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 3 && argc <= 4 && !strcmp(argv[1], "bios"))
		return bios(argv[2], argc == 4 ? argv[3] : "/usr/lib/bishop-boot");
	fprintf(stderr, "usage: bishop-boot bios DEVICE [DIR]\n"
			"  make a disk with an EFI system partition start Bishop on a BIOS computer\n");
	return 2;
}
