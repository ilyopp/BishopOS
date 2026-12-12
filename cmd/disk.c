#include <crc.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define BLKRRPART 0x125f
#define BLKSSZGET 0x1268
#define BLKGETSIZE64 0x80081272
#define ENTRIES 128
#define MIB (1024 * 1024ULL)

static const char esp_type[] = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B";
static const char linux_type[] = "0FC63DAF-8483-4772-8E79-3D69D8477DE4";

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "disk: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static char *sys_read(const char *dir, const char *name, char *buf, size_t size)
{
	char path[512];
	int fd;
	ssize_t n;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	*buf = 0;
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return buf;
	n = read(fd, buf, size - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		buf[--n] = 0;
	return buf;
}

static void human(unsigned long long bytes, char *out)
{
	const char *u = "KMGTP";
	double v = bytes / 1024.0;
	while (v >= 1024 && u[1]) {
		v /= 1024;
		u++;
	}
	sprintf(out, "%.1f%c", v, *u);
}

static int list(void)
{
	DIR *d = opendir("/sys/block");
	struct dirent *e;
	if (!d)
		die("/sys/block: %s", strerror(errno));
	while ((e = readdir(d))) {
		char dir[300], buf[256], size[32], model[128];
		DIR *p;
		struct dirent *pe;
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3) ||
		    !strncmp(e->d_name, "zram", 4))
			continue;
		snprintf(dir, sizeof dir, "/sys/block/%s", e->d_name);
		human(strtoull(sys_read(dir, "size", buf, sizeof buf), NULL, 10) * 512, size);
		sys_read(dir, "device/model", model, sizeof model);
		printf("/dev/%-10s %8s  %s%s%s\n", e->d_name, size, model, *model ? " " : "",
		       !strcmp(sys_read(dir, "removable", buf, sizeof buf), "1") ? "(removable)" : "");
		if (!(p = opendir(dir)))
			continue;
		while ((pe = readdir(p))) {
			char pdir[600], label[128];
			if (strncmp(pe->d_name, e->d_name, strlen(e->d_name)))
				continue;
			snprintf(pdir, sizeof pdir, "%s/%s", dir, pe->d_name);
			human(strtoull(sys_read(pdir, "size", buf, sizeof buf), NULL, 10) * 512, size);
			sys_read(pdir, "uevent", buf, sizeof buf);
			*label = 0;
			if (strstr(buf, "PARTNAME="))
				snprintf(label, sizeof label, "%.*s", (int)strcspn(strstr(buf, "PARTNAME=") + 9, "\n"),
					 strstr(buf, "PARTNAME=") + 9);
			printf("  /dev/%-8s %8s  %s\n", pe->d_name, size, label);
		}
		closedir(p);
	}
	closedir(d);
	return 0;
}

static void put16(unsigned char *p, uint16_t v)
{
	p[0] = v;
	p[1] = v >> 8;
}

static void put32(unsigned char *p, uint32_t v)
{
	put16(p, v);
	put16(p + 2, v >> 16);
}

static void put64(unsigned char *p, uint64_t v)
{
	put32(p, v);
	put32(p + 4, v >> 32);
}

static void guid_parse(const char *s, unsigned char *g)
{
	static const int order[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
	int i;
	for (i = 0; i < 16; i++) {
		while (*s == '-')
			s++;
		char hex[3] = { s[0], s[1], 0 };
		g[order[i]] = strtoul(hex, NULL, 16);
		s += 2;
	}
}

static void guid_random(unsigned char *g)
{
	if (getrandom(g, 16, 0) != 16)
		die("no random numbers");
	g[7] = (g[7] & 0x0f) | 0x40;
	g[8] = (g[8] & 0x3f) | 0x80;
}

static void entry(unsigned char *e, const char *type, uint64_t first, uint64_t last, const char *name)
{
	int i;
	guid_parse(type, e);
	guid_random(e + 16);
	put64(e + 32, first);
	put64(e + 40, last);
	for (i = 0; name[i] && i < 36; i++)
		put16(e + 56 + 2 * i, (unsigned char)name[i]);
}

static void header(unsigned char *h, const unsigned char *guid, uint64_t me, uint64_t alt, uint64_t first,
		   uint64_t last, uint64_t table, uint32_t tcrc)
{
	memcpy(h, "EFI PART", 8);
	put32(h + 8, 0x00010000);
	put32(h + 12, 92);
	put64(h + 24, me);
	put64(h + 32, alt);
	put64(h + 40, first);
	put64(h + 48, last);
	memcpy(h + 56, guid, 16);
	put64(h + 72, table);
	put32(h + 80, ENTRIES);
	put32(h + 84, 128);
	put32(h + 88, tcrc);
	put32(h + 16, crc32(0, h, 92));
}

static void pwrite_all(int fd, const void *buf, size_t len, uint64_t off)
{
	const char *p = buf;
	while (len) {
		ssize_t n = pwrite(fd, p, len, off);
		if (n <= 0)
			die("write failed: %s", strerror(errno));
		p += n;
		off += n;
		len -= n;
	}
}

static void part_name(const char *dev, int n, char *out, size_t size)
{
	size_t l = strlen(dev);
	snprintf(out, size, "%s%s%d", dev, l && dev[l - 1] >= '0' && dev[l - 1] <= '9' ? "p" : "", n);
}

static int gpt(const char *dev, unsigned esp_mib)
{
	char base[64] = "";
	unsigned char table[ENTRIES * 128], *h, mbr[512], zero[65536];
	unsigned long long bytes;
	uint64_t lbas, tsec, first, last, esp_start, esp_end, root_start, root_end, align;
	int fd = open(dev, O_RDWR | O_CLOEXEC | O_EXCL), ss = 512, i;
	unsigned char disk_guid[16];
	char p1[64], p2[64];
	struct stat st;
	if (fd < 0)
		die("%s: %s (is it in use?)", dev, strerror(errno));
	if (fstat(fd, &st) < 0 || (!S_ISBLK(st.st_mode) && !S_ISREG(st.st_mode)))
		die("%s is not a disk", dev);
	if (S_ISBLK(st.st_mode)) {
		char sys[96], uev[512], *nm;
		if (ioctl(fd, BLKGETSIZE64, &bytes) < 0)
			die("%s: cannot read its size", dev);
		ioctl(fd, BLKSSZGET, &ss);
		snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u", major(st.st_rdev), minor(st.st_rdev));
		if (*sys_read(sys, "partition", uev, sizeof uev))
			die("%s is a partition, give the whole disk", dev);
		sys_read(sys, "uevent", uev, sizeof uev);
		if ((nm = strstr(uev, "DEVNAME=")))
			snprintf(base, sizeof base, "/dev/%.*s", (int)strcspn(nm + 8, "\n"), nm + 8);
	} else
		bytes = st.st_size;
	if (ss != 512 && ss != 4096)
		die("%s: unusual sector size", dev);
	if (!esp_mib)
		esp_mib = ss == 4096 ? 512 : 256;
	if (ss == 4096 && esp_mib < 260)
		die("disks with 4096-byte sectors need an EFI partition of 260 MiB or more");
	lbas = bytes / ss;
	tsec = ENTRIES * 128 / ss;
	align = MIB / ss;
	first = 2 + tsec;
	last = lbas - 2 - tsec;
	esp_start = align;
	esp_end = esp_start + esp_mib * align - 1;
	root_start = esp_end + 1;
	root_end = (last + 1) / align * align - 1;
	if (lbas < 4 * align || root_end <= root_start + 64 * align)
		die("%s is too small", dev);
	if (!(h = calloc(1, ss)))
		die("out of memory");
	memset(table, 0, sizeof table);
	entry(table, esp_type, esp_start, esp_end, "EFI system");
	entry(table + 128, linux_type, root_start, root_end, "bishop");
	guid_random(disk_guid);
	memset(zero, 0, sizeof zero);
	for (i = 0; i < 16; i++) {
		pwrite_all(fd, zero, sizeof zero, (uint64_t)i * sizeof zero);
		pwrite_all(fd, zero, sizeof zero, bytes - (uint64_t)(i + 1) * sizeof zero);
	}
	memset(mbr, 0, sizeof mbr);
	mbr[446 + 1] = 0;
	mbr[446 + 2] = 2;
	mbr[446 + 4] = 0xee;
	mbr[446 + 5] = mbr[446 + 6] = mbr[446 + 7] = 0xff;
	put32(mbr + 446 + 8, 1);
	put32(mbr + 446 + 12, lbas - 1 > 0xffffffffULL ? 0xffffffff : lbas - 1);
	mbr[510] = 0x55;
	mbr[511] = 0xaa;
	pwrite_all(fd, mbr, 512, 0);
	pwrite_all(fd, table, sizeof table, 2ULL * ss);
	pwrite_all(fd, table, sizeof table, (lbas - 1 - tsec) * ss);
	header(h, disk_guid, 1, lbas - 1, first, last, 2, crc32(0, table, sizeof table));
	pwrite_all(fd, h, ss, 1ULL * ss);
	memset(h, 0, ss);
	header(h, disk_guid, lbas - 1, 1, first, last, lbas - 1 - tsec, crc32(0, table, sizeof table));
	pwrite_all(fd, h, ss, (lbas - 1) * ss);
	pwrite_all(fd, zero, sizeof zero, esp_start * ss);
	pwrite_all(fd, zero, sizeof zero, root_start * ss);
	if (fsync(fd) < 0)
		die("%s: %s", dev, strerror(errno));
	if (S_ISBLK(st.st_mode) && ioctl(fd, BLKRRPART, 0) < 0)
		die("%s: the kernel still uses the old partitions, restart and try again", dev);
	close(fd);
	part_name(*base ? base : dev, 1, p1, sizeof p1);
	part_name(*base ? base : dev, 2, p2, sizeof p2);
	printf("%s %s\n", p1, p2);
	free(h);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 1)
		return list();
	if (argc >= 3 && argc <= 4 && !strcmp(argv[1], "gpt")) {
		unsigned esp = argc == 4 ? strtoul(argv[3], NULL, 10) : 0;
		if (argc == 4 && (esp < 33 || esp > 4096))
			die("the EFI partition takes 33 to 4096 MiB");
		return gpt(argv[2], esp);
	}
	fprintf(stderr, "usage: disk                      list disks and partitions\n"
			"       disk gpt DEV [esp-MiB]    erase DEV: EFI partition and one Bishop partition\n");
	return 2;
}
