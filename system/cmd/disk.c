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

struct disk {
	int fd, ss, blk;
	unsigned long long bytes;
	uint64_t lbas, tsec, first, last, align;
	char base[64];
};

static void open_disk(const char *dev, struct disk *d, int excl)
{
	struct stat st;
	memset(d, 0, sizeof *d);
	d->ss = 512;
	if ((d->fd = open(dev, O_RDWR | O_CLOEXEC | (excl ? O_EXCL : 0))) < 0)
		die("%s: %s (is it in use?)", dev, strerror(errno));
	if (fstat(d->fd, &st) < 0 || (!S_ISBLK(st.st_mode) && !S_ISREG(st.st_mode)))
		die("%s is not a disk", dev);
	if ((d->blk = S_ISBLK(st.st_mode))) {
		char sys[96], uev[512], *nm;
		if (ioctl(d->fd, BLKGETSIZE64, &d->bytes) < 0)
			die("%s: cannot read its size", dev);
		ioctl(d->fd, BLKSSZGET, &d->ss);
		snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u", major(st.st_rdev), minor(st.st_rdev));
		if (*sys_read(sys, "partition", uev, sizeof uev))
			die("%s is a partition, give the whole disk", dev);
		sys_read(sys, "uevent", uev, sizeof uev);
		if ((nm = strstr(uev, "DEVNAME=")))
			snprintf(d->base, sizeof d->base, "/dev/%.*s", (int)strcspn(nm + 8, "\n"), nm + 8);
	} else
		d->bytes = st.st_size;
	if (!*d->base)
		snprintf(d->base, sizeof d->base, "%s", dev);
	if (d->ss != 512 && d->ss != 4096)
		die("%s: unusual sector size", dev);
	d->lbas = d->bytes / d->ss;
	d->tsec = ENTRIES * 128 / d->ss;
	d->align = MIB / d->ss;
	d->first = 2 + d->tsec;
	d->last = d->lbas - 2 - d->tsec;
	if (d->lbas < 64 * d->align)
		die("%s is too small", dev);
}

static const struct role {
	const char *name, *type, *label;
} roles[] = {
	{ "efi", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EFI system" },
	{ "root", "4F68BCE3-E8CD-4DB1-96E7-FBCAF984B709", "bishop" },
	{ "home", "933AC7E1-2EB4-4F13-B844-0E14E2AEF915", "home" },
	{ "swap", "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "swap" },
	{ "data", "0FC63DAF-8483-4772-8E79-3D69D8477DE4", "data" },
};

struct want {
	const struct role *role;
	uint64_t mib;
};

static int parse_wants(int n, char **args, struct want *w)
{
	int i, j;
	for (i = 0; i < n; i++) {
		char *c = strchr(args[i], ':'), *end;
		w[i].role = NULL;
		for (j = 0; c && j < (int)(sizeof roles / sizeof *roles); j++)
			if ((size_t)(c - args[i]) == strlen(roles[j].name) && !strncmp(args[i], roles[j].name, c - args[i]))
				w[i].role = &roles[j];
		if (!w[i].role)
			die("%s: say ROLE:MiB or ROLE:rest, ROLE being efi, root, home, swap or data", args[i]);
		if (!strcmp(c + 1, "rest")) {
			if (i != n - 1)
				die("only the last partition can take the rest");
			w[i].mib = 0;
		} else if ((w[i].mib = strtoull(c + 1, &end, 10)) < 1 || *end)
			die("%s: not a size in MiB", args[i]);
		if (w[i].role == &roles[0] && w[i].mib && (w[i].mib < 33 || w[i].mib > 4096))
			die("the EFI partition takes 33 to 4096 MiB");
	}
	return n;
}

static void write_gpt(struct disk *d, unsigned char *table, const unsigned char *guid)
{
	unsigned char *h = calloc(1, d->ss), mbr[512];
	uint32_t tcrc = crc32(0, table, ENTRIES * 128);
	if (!h)
		die("out of memory");
	memset(mbr, 0, sizeof mbr);
	mbr[446 + 2] = 2;
	mbr[446 + 4] = 0xee;
	mbr[446 + 5] = mbr[446 + 6] = mbr[446 + 7] = 0xff;
	put32(mbr + 446 + 8, 1);
	put32(mbr + 446 + 12, d->lbas - 1 > 0xffffffffULL ? 0xffffffff : d->lbas - 1);
	mbr[510] = 0x55;
	mbr[511] = 0xaa;
	pwrite_all(d->fd, mbr, 512, 0);
	pwrite_all(d->fd, table, ENTRIES * 128, 2ULL * d->ss);
	pwrite_all(d->fd, table, ENTRIES * 128, (d->lbas - 1 - d->tsec) * d->ss);
	header(h, guid, 1, d->lbas - 1, d->first, d->last, 2, tcrc);
	pwrite_all(d->fd, h, d->ss, 1ULL * d->ss);
	memset(h, 0, d->ss);
	header(h, guid, d->lbas - 1, 1, d->first, d->last, d->lbas - 1 - d->tsec, tcrc);
	pwrite_all(d->fd, h, d->ss, (d->lbas - 1) * d->ss);
	free(h);
}

static int place(struct disk *d, unsigned char *table, int slot, uint64_t start, uint64_t end, int n, struct want *w,
		 int *made)
{
	static unsigned char zero[65536];
	int i;
	for (i = 0; i < n; i++, slot++) {
		uint64_t size = w[i].mib ? w[i].mib * d->align : (end + 1 - start) / d->align * d->align;
		while (slot < ENTRIES && memcmp(table + slot * 128, zero, 16))
			slot++;
		if (slot == ENTRIES)
			die("the partition table is full");
		if (size < 8 * d->align || start + size - 1 > end)
			die("not enough room for the %s partition", w[i].role->name);
		entry(table + slot * 128, w[i].role->type, start, start + size - 1, w[i].role->label);
		pwrite_all(d->fd, zero, sizeof zero, start * d->ss);
		made[i] = slot + 1;
		start += size;
	}
	return 0;
}

static void announce(struct disk *d, int n, struct want *w, int *made)
{
	char p[80];
	int i;
	for (i = 0; i < n; i++) {
		part_name(d->base, made[i], p, sizeof p);
		printf("%s %s\n", p, w[i].role->name);
	}
}

static int gpt(const char *dev, int n, char **args)
{
	static unsigned char table[ENTRIES * 128], zero[65536];
	struct want w[16];
	struct disk d;
	unsigned char guid[16];
	int made[16], i;
	char *dflt[2] = { "efi:0", "root:rest" };
	open_disk(dev, &d, 1);
	if (!n) {
		static char efi[16];
		snprintf(efi, sizeof efi, "efi:%d", d.ss == 4096 ? 512 : 256);
		dflt[0] = efi;
		args = dflt;
		n = 2;
	}
	if (n > 16)
		die("16 partitions at most");
	parse_wants(n, args, w);
	for (i = 0; i < n; i++)
		if (d.ss == 4096 && w[i].role == &roles[0] && w[i].mib < 260)
			die("disks with 4096-byte sectors need an EFI partition of 260 MiB or more");
	memset(table, 0, sizeof table);
	guid_random(guid);
	place(&d, table, 0, d.align, d.last, n, w, made);
	for (i = 0; i < 16; i++) {
		pwrite_all(d.fd, zero, sizeof zero, (uint64_t)i * sizeof zero);
		pwrite_all(d.fd, zero, sizeof zero, d.bytes - (uint64_t)(i + 1) * sizeof zero);
	}
	write_gpt(&d, table, guid);
	if (fsync(d.fd) < 0)
		die("%s: %s", dev, strerror(errno));
	if (d.blk && ioctl(d.fd, BLKRRPART, 0) < 0)
		die("%s: the kernel still uses the old partitions, restart and try again", dev);
	close(d.fd);
	announce(&d, n, w, made);
	return 0;
}

static int read_gpt(struct disk *d, unsigned char *table, unsigned char *guid)
{
	unsigned char *h = calloc(1, d->ss);
	uint32_t crc;
	if (!h)
		die("out of memory");
	if (pread(d->fd, h, d->ss, d->ss) != d->ss || memcmp(h, "EFI PART", 8))
		die("no GPT partition table on this disk");
	crc = h[16] | h[17] << 8 | h[18] << 16 | (uint32_t)h[19] << 24;
	memset(h + 16, 0, 4);
	if (crc32(0, h, 92) != crc || h[80] != ENTRIES || h[84] != 128 || h[81] || h[82] || h[83] ||
	    pread(d->fd, table, ENTRIES * 128, 2ULL * d->ss) != ENTRIES * 128 ||
	    crc32(0, table, ENTRIES * 128) != (uint32_t)(h[88] | h[89] << 8 | h[90] << 16 | (uint32_t)h[91] << 24))
		die("the partition table is damaged");
	memcpy(guid, h + 56, 16);
	free(h);
	return 0;
}

static uint64_t get64(const unsigned char *p)
{
	uint64_t v = 0;
	int i;
	for (i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static void largest_gap(struct disk *d, const unsigned char *table, uint64_t *gs, uint64_t *ge)
{
	static const unsigned char zero[16];
	uint64_t pos = d->align, best = 0, s, e, next;
	int i;
	*gs = *ge = 0;
	for (;;) {
		next = d->last + 1;
		for (i = 0; i < ENTRIES; i++) {
			const unsigned char *t = table + i * 128;
			if (!memcmp(t, zero, 16))
				continue;
			s = get64(t + 32);
			e = get64(t + 40);
			if (s <= pos && e >= pos) {
				pos = e + 1;
				i = -1;
				continue;
			}
			if (s > pos && s < next)
				next = s;
		}
		s = (pos + d->align - 1) / d->align * d->align;
		e = next - 1;
		if (s <= e && e - s + 1 > best) {
			best = e - s + 1;
			*gs = s;
			*ge = e;
		}
		if (next > d->last)
			break;
		pos = next;
	}
}

struct blkpg_partition {
	long long start, length;
	int pno;
	char devname[64], volname[64];
};

struct blkpg_ioctl_arg {
	int op, flags, datalen;
	void *data;
};

static int add(const char *dev, int n, char **args)
{
	static unsigned char table[ENTRIES * 128];
	struct want w[16];
	struct disk d;
	unsigned char guid[16];
	uint64_t gs, ge;
	int made[16], i;
	open_disk(dev, &d, 0);
	if (n < 1 || n > 16)
		die("say which partitions to add");
	parse_wants(n, args, w);
	read_gpt(&d, table, guid);
	largest_gap(&d, table, &gs, &ge);
	if (!gs)
		die("%s has no free space", dev);
	place(&d, table, 0, gs, ge, n, w, made);
	write_gpt(&d, table, guid);
	if (fsync(d.fd) < 0)
		die("%s: %s", dev, strerror(errno));
	if (d.blk && ioctl(d.fd, BLKRRPART, 0) < 0)
		for (i = 0; i < n; i++) {
			const unsigned char *t = table + (made[i] - 1) * 128;
			struct blkpg_partition p = { (long long)(get64(t + 32) * d.ss),
						     (long long)((get64(t + 40) - get64(t + 32) + 1) * d.ss), made[i], "", "" };
			struct blkpg_ioctl_arg a = { 1, 0, sizeof p, &p };
			if (ioctl(d.fd, 0x1269, &a) < 0)
				die("the kernel cannot see the new partitions yet: restart, then use them");
		}
	close(d.fd);
	announce(&d, n, w, made);
	return 0;
}

static int show_free(const char *dev)
{
	static unsigned char table[ENTRIES * 128];
	unsigned char guid[16];
	struct disk d;
	uint64_t gs, ge;
	int fd;
	open_disk(dev, &d, 0);
	fd = d.fd;
	read_gpt(&d, table, guid);
	largest_gap(&d, table, &gs, &ge);
	close(fd);
	printf("%llu\n", gs ? (unsigned long long)((ge - gs + 1) / d.align) : 0ULL);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 1)
		return list();
	if (argc >= 3 && !strcmp(argv[1], "gpt")) {
		if (argc == 4 && !strchr(argv[3], ':')) {
			static char efi[24], *pair[2] = { efi, "root:rest" };
			snprintf(efi, sizeof efi, "efi:%s", argv[3]);
			return gpt(argv[2], 2, pair);
		}
		return gpt(argv[2], argc - 3, argv + 3);
	}
	if (argc >= 4 && !strcmp(argv[1], "add"))
		return add(argv[2], argc - 3, argv + 3);
	if (argc == 3 && !strcmp(argv[1], "free"))
		return show_free(argv[2]);
	fprintf(stderr, "usage: disk                          list disks and partitions\n"
			"       disk gpt DEV [ROLE:SIZE...]    erase DEV and make new partitions (default: efi and root)\n"
			"       disk add DEV ROLE:SIZE...      add partitions in the largest free space of DEV\n"
			"       disk free DEV                  MiB in the largest free space of DEV\n"
			"ROLE is efi, root, home, swap or data; SIZE is in MiB, or rest for the last one\n");
	return 2;
}
