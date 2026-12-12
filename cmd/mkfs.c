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
#include <time.h>
#include <unistd.h>

#define BLKSSZGET 0x1268
#define BLKGETSIZE64 0x80081272
#define BS 4096
#define BPG 32768
#define ISIZE 256

static int fd;

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "mkfs: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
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

static void be32(unsigned char *p, uint32_t v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

static void out(const void *buf, size_t len, uint64_t off)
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

static void zero(uint64_t off, uint64_t len)
{
	static unsigned char z[1 << 16];
	while (len) {
		size_t n = len < sizeof z ? len : sizeof z;
		out(z, n, off);
		off += n;
		len -= n;
	}
}

static void random_bytes(unsigned char *p, size_t n)
{
	if (getrandom(p, n, 0) != (ssize_t)n)
		die("no random numbers");
}

static void show_uuid(const unsigned char *u)
{
	int i;
	for (i = 0; i < 16; i++)
		printf("%02x%s", u[i], i == 3 || i == 5 || i == 7 || i == 9 ? "-" : "");
	printf("\n");
}

static uint16_t crc16(uint16_t crc, const unsigned char *p, size_t n)
{
	int k;
	while (n--) {
		crc ^= *p++;
		for (k = 0; k < 8; k++)
			crc = crc & 1 ? (crc >> 1) ^ 0xa001 : crc >> 1;
	}
	return crc;
}

static int has_super(uint32_t g)
{
	static const int bases[] = { 3, 5, 7 };
	int i;
	if (g <= 1)
		return 1;
	for (i = 0; i < 3; i++) {
		uint32_t v = bases[i];
		while (v < g)
			v *= bases[i];
		if (v == g)
			return 1;
	}
	return 0;
}

struct group {
	uint32_t start, blocks, bbitmap, ibitmap, itable, data, used;
};

static void extent_inode(unsigned char *ino, uint16_t mode, uint16_t links, uint64_t size, uint32_t first,
			 uint32_t count, uint32_t now)
{
	unsigned char *e = ino + 40;
	int n = 0;
	memset(ino, 0, ISIZE);
	put16(ino, mode);
	put32(ino + 4, size);
	put32(ino + 8, now);
	put32(ino + 12, now);
	put32(ino + 16, now);
	put16(ino + 26, links);
	put32(ino + 28, (uint32_t)count * (BS / 512));
	put32(ino + 32, 0x80000);
	put32(ino + 108, size >> 32);
	put16(ino + 128, 32);
	put32(ino + 144, now);
	put16(e, 0xf30a);
	put16(e + 4, 4);
	while (count && n < 4) {
		uint32_t len = count > 32768 ? 32768 : count;
		unsigned char *x = e + 12 + 12 * n;
		put32(x, (uint32_t)n * 32768);
		put16(x + 4, len);
		put32(x + 8, first);
		first += len;
		count -= len;
		n++;
	}
	put16(e + 2, n);
}

static void dirent(unsigned char *p, uint32_t ino, uint16_t rec, const char *name)
{
	put32(p, ino);
	put16(p + 4, rec);
	p[6] = strlen(name);
	p[7] = 2;
	memcpy(p + 8, name, strlen(name));
}

static void ext4(uint64_t bytes, const char *label)
{
	uint64_t total = bytes / BS;
	uint32_t blocks, ngroups, ipg, itb, gdtb, g, jsize, jg = 0, jstart, rootb, lfb, now = time(NULL);
	uint64_t free_blocks = 0, free_inodes = 0;
	unsigned char sb[1024], *gdt, *bitmap, block[BS], uuid[16], seed[16];
	struct group *gr;
	if (total < 2048)
		die("an ext4 filesystem needs at least 8 MiB");
	if (total > 0xffffffffULL) {
		fprintf(stderr, "mkfs: using the first 16 TiB\n");
		total = 0xffffffffULL;
	}
	blocks = total;
	ngroups = (blocks + BPG - 1) / BPG;
	if (ngroups > 1) {
		uint32_t g = ngroups - 1, meta = (has_super(g) ? 1 + (ngroups * 32 + BS - 1) / BS : 0) + 2 + 512;
		if (blocks - g * BPG < meta + 64 || blocks - g * BPG < 1024) {
			ngroups--;
			blocks = ngroups * BPG;
		}
	}
	ipg = (uint32_t)(((uint64_t)blocks * BS / 16384 + ngroups - 1) / ngroups);
	ipg = (ipg + 15) / 16 * 16;
	if (ipg < 32)
		ipg = 32;
	if (ipg > 8192)
		ipg = 8192;
	itb = ipg * ISIZE / BS;
	gdtb = (ngroups * 32 + BS - 1) / BS;
	jsize = blocks < 32768 ? 1024 : blocks < 262144 ? 4096 : 16384;
	if (!(gr = calloc(ngroups, sizeof *gr)) || !(gdt = calloc(gdtb, BS)) || !(bitmap = malloc(BS)))
		die("out of memory");
	for (g = 0; g < ngroups; g++) {
		struct group *x = &gr[g];
		uint32_t off;
		x->start = g * BPG;
		x->blocks = g == ngroups - 1 ? blocks - x->start : BPG;
		off = x->start + (has_super(g) ? 1 + gdtb : 0);
		x->bbitmap = off;
		x->ibitmap = off + 1;
		x->itable = off + 2;
		x->data = off + 2 + itb;
		x->used = x->data - x->start;
		if (x->used + 64 > x->blocks)
			die("the last block group is too small, use a slightly different size");
	}
	rootb = gr[0].data;
	lfb = rootb + 1;
	gr[0].used += 2;
	for (g = ngroups > 2 ? ngroups / 2 : 0;; g = (g + 1) % ngroups) {
		if (gr[g].blocks - gr[g].used >= jsize)
			break;
		if (g == (ngroups > 2 ? ngroups / 2 : 0) - 1 || (ngroups <= 2 && g == ngroups - 1))
			die("no room for the journal");
	}
	jg = g;
	jstart = gr[jg].start + gr[jg].used;
	gr[jg].used += jsize;
	random_bytes(uuid, 16);
	uuid[6] = (uuid[6] & 0x0f) | 0x40;
	uuid[8] = (uuid[8] & 0x3f) | 0x80;
	random_bytes(seed, 16);
	for (g = 0; g < ngroups; g++) {
		struct group *x = &gr[g];
		unsigned char *d = gdt + 32 * g, le[4];
		uint16_t crc, flags = 0;
		uint32_t fb = x->blocks - x->used, fi = g ? ipg : ipg - 11;
		put32(d, x->bbitmap);
		put32(d + 4, x->ibitmap);
		put32(d + 8, x->itable);
		put16(d + 12, fb);
		put16(d + 14, fi);
		put16(d + 16, g ? 0 : 2);
		if (g)
			flags |= 1;
		if (g && g != jg && g != ngroups - 1)
			flags |= 2;
		put16(d + 18, flags);
		put16(d + 28, g ? ipg : ipg - 11);
		put32(le, g);
		crc = crc16(0xffff, uuid, 16);
		crc = crc16(crc, le, 4);
		crc = crc16(crc, d, 30);
		put16(d + 30, crc);
		free_blocks += fb;
		free_inodes += fi;
	}
	memset(sb, 0, sizeof sb);
	put32(sb, ipg * ngroups);
	put32(sb + 4, blocks);
	put32(sb + 8, blocks / 100);
	put32(sb + 12, free_blocks);
	put32(sb + 16, free_inodes);
	put32(sb + 24, 2);
	put32(sb + 28, 2);
	put32(sb + 32, BPG);
	put32(sb + 36, BPG);
	put32(sb + 40, ipg);
	put32(sb + 48, now);
	put16(sb + 54, 0xffff);
	put16(sb + 56, 0xef53);
	put16(sb + 58, 1);
	put16(sb + 60, 1);
	put32(sb + 64, now);
	put32(sb + 76, 1);
	put32(sb + 84, 11);
	put16(sb + 88, ISIZE);
	put32(sb + 92, 0x4 | 0x8 | 0x20);
	put32(sb + 96, 0x2 | 0x40);
	put32(sb + 100, 0x1 | 0x2 | 0x8 | 0x10 | 0x20 | 0x40);
	memcpy(sb + 104, uuid, 16);
	strncpy((char *)sb + 120, label, 16);
	put32(sb + 224, 8);
	memcpy(sb + 236, seed, 16);
	sb[252] = 1;
	sb[253] = 1;
	put32(sb + 256, 0x4 | 0x8);
	put32(sb + 264, now);
	put16(sb + 348, 32);
	put16(sb + 350, 32);
	put32(sb + 352, 1);
	{
		unsigned char ino[ISIZE];
		extent_inode(ino, 0100600, 1, (uint64_t)jsize * BS, jstart, jsize, now);
		memcpy(sb + 268, ino + 40, 60);
		put32(sb + 268 + 64, (uint32_t)jsize * BS);
	}
	zero(0, BS);
	for (g = 0; g < ngroups; g++) {
		struct group *x = &gr[g];
		uint32_t b;
		if (has_super(g)) {
			put16(sb + 90, g);
			out(sb, 1024, g ? (uint64_t)x->start * BS : 1024);
			if (g)
				zero((uint64_t)x->start * BS + 1024, BS - 1024);
			out(gdt, (size_t)gdtb * BS, (uint64_t)(x->start + 1) * BS);
		}
		if (g == 0 || g == jg || g == ngroups - 1) {
			memset(bitmap, 0, BS);
			for (b = 0; b < BPG; b++)
				if (b < x->used || b >= x->blocks)
					bitmap[b / 8] |= 1 << (b % 8);
			if (g == jg && g) {
				memset(bitmap, 0, BS);
				for (b = 0; b < BPG; b++)
					if (b < x->data - x->start || b >= x->blocks ||
					    (x->start + b >= jstart && x->start + b < jstart + jsize))
						bitmap[b / 8] |= 1 << (b % 8);
			}
			out(bitmap, BS, (uint64_t)x->bbitmap * BS);
		}
	}
	memset(bitmap, 0, BS);
	for (g = 0; g < 11; g++)
		bitmap[g / 8] |= 1 << (g % 8);
	for (g = ipg; g < BS * 8; g++)
		bitmap[g / 8] |= 1 << (g % 8);
	out(bitmap, BS, (uint64_t)gr[0].ibitmap * BS);
	zero((uint64_t)gr[0].itable * BS, BS);
	{
		unsigned char ino[ISIZE];
		extent_inode(ino, 040755, 3, BS, rootb, 1, now);
		out(ino, ISIZE, (uint64_t)gr[0].itable * BS + 1 * ISIZE);
		extent_inode(ino, 0100600, 1, (uint64_t)jsize * BS, jstart, jsize, now);
		out(ino, ISIZE, (uint64_t)gr[0].itable * BS + 7 * ISIZE);
		extent_inode(ino, 040700, 2, BS, lfb, 1, now);
		out(ino, ISIZE, (uint64_t)gr[0].itable * BS + 10 * ISIZE);
	}
	memset(block, 0, BS);
	dirent(block, 2, 12, ".");
	dirent(block + 12, 2, 12, "..");
	dirent(block + 24, 11, BS - 24, "lost+found");
	out(block, BS, (uint64_t)rootb * BS);
	memset(block, 0, BS);
	dirent(block, 11, 12, ".");
	dirent(block + 12, 2, BS - 12, "..");
	out(block, BS, (uint64_t)lfb * BS);
	zero((uint64_t)jstart * BS, (uint64_t)jsize * BS);
	memset(block, 0, BS);
	be32(block, 0xc03b3998);
	be32(block + 4, 4);
	be32(block + 12, BS);
	be32(block + 16, jsize);
	be32(block + 20, 1);
	be32(block + 24, 1);
	memcpy(block + 48, uuid, 16);
	be32(block + 64, 1);
	out(block, BS, (uint64_t)jstart * BS);
	show_uuid(uuid);
	free(gr);
	free(gdt);
	free(bitmap);
}

static uint32_t part_start(struct stat *st)
{
	char path[64], buf[32];
	int f;
	ssize_t n;
	if (!S_ISBLK(st->st_mode))
		return 0;
	snprintf(path, sizeof path, "/sys/dev/block/%u:%u/start", major(st->st_rdev), minor(st->st_rdev));
	if ((f = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return 0;
	n = read(f, buf, sizeof buf - 1);
	close(f);
	buf[n > 0 ? n : 0] = 0;
	return strtoul(buf, NULL, 10);
}

static void vfat(uint64_t bytes, int ss, uint32_t hidden, const char *label)
{
	uint32_t total = bytes / ss > 0xffffffffULL ? 0xffffffff : bytes / ss, reserved = 32, spc, fatsz, clusters,
		 volid;
	unsigned char boot[512], info[512], *fat0, name[11];
	size_t i;
	for (spc = ss == 512 ? 8 : 1;; spc /= 2) {
		fatsz = (total - reserved + (256 * spc + 2) / 2 - 1) / ((256 * spc + 2) / 2);
		fatsz = (fatsz * 512 + ss - 1) / ss;
		clusters = (total - reserved - 2 * fatsz) / spc;
		if (clusters >= 65525 || spc == 1)
			break;
	}
	if (clusters < 65525 || clusters > 0x0ffffff5)
		die("an EFI (FAT32) partition needs 33 MiB (260 MiB on 4096-byte sectors) to 1 TiB");
	random_bytes((unsigned char *)&volid, 4);
	memset(name, ' ', 11);
	for (i = 0; label[i] && i < 11; i++)
		name[i] = label[i] >= 'a' && label[i] <= 'z' ? label[i] - 32 : label[i];
	memset(boot, 0, sizeof boot);
	boot[0] = 0xeb;
	boot[1] = 0x58;
	boot[2] = 0x90;
	memcpy(boot + 3, "BISHOP  ", 8);
	put16(boot + 11, ss);
	boot[13] = spc;
	put16(boot + 14, reserved);
	boot[16] = 2;
	boot[21] = 0xf8;
	put16(boot + 24, 32);
	put16(boot + 26, 64);
	put32(boot + 28, hidden);
	put32(boot + 32, total);
	put32(boot + 36, fatsz);
	put32(boot + 44, 2);
	put16(boot + 48, 1);
	put16(boot + 50, 6);
	boot[64] = 0x80;
	boot[66] = 0x29;
	put32(boot + 67, volid);
	memcpy(boot + 71, name, 11);
	memcpy(boot + 82, "FAT32   ", 8);
	boot[510] = 0x55;
	boot[511] = 0xaa;
	memset(info, 0, sizeof info);
	put32(info, 0x41615252);
	put32(info + 484, 0x61417272);
	put32(info + 488, clusters - 1);
	put32(info + 492, 3);
	put32(info + 508, 0xaa550000);
	zero(0, (uint64_t)(reserved + 2 * fatsz + spc) * ss);
	out(boot, 512, 0);
	out(info, 512, ss);
	out(boot, 512, 6ULL * ss);
	out(info, 512, 7ULL * ss);
	if (!(fat0 = calloc(1, 12)))
		die("out of memory");
	put32(fat0, 0x0ffffff8);
	put32(fat0 + 4, 0x0fffffff);
	put32(fat0 + 8, 0x0fffffff);
	out(fat0, 12, (uint64_t)reserved * ss);
	out(fat0, 12, (uint64_t)(reserved + fatsz) * ss);
	free(fat0);
	if (*label) {
		unsigned char ent[32];
		memset(ent, 0, sizeof ent);
		memcpy(ent, name, 11);
		ent[11] = 0x08;
		out(ent, 32, (uint64_t)(reserved + 2 * fatsz) * ss);
	}
	printf("%04X-%04X\n", volid >> 16, volid & 0xffff);
}

int main(int argc, char **argv)
{
	const char *type = NULL, *label = "", *dev;
	struct stat st;
	unsigned long long bytes;
	int i, ss = 512;
	for (i = 1; i < argc - 1; i++)
		if (!strcmp(argv[i], "-t"))
			type = argv[++i];
		else if (!strcmp(argv[i], "-L"))
			label = argv[++i];
		else
			break;
	if (i != argc - 1 || !type || (strcmp(type, "ext4") && strcmp(type, "vfat"))) {
		fprintf(stderr, "usage: mkfs -t ext4|vfat [-L label] DEV\n");
		return 2;
	}
	dev = argv[i];
	if ((fd = open(dev, O_RDWR | O_CLOEXEC | O_EXCL)) < 0)
		die("%s: %s (is it mounted?)", dev, strerror(errno));
	if (fstat(fd, &st) < 0 || (!S_ISBLK(st.st_mode) && !S_ISREG(st.st_mode)))
		die("%s is not a disk or partition", dev);
	if (S_ISBLK(st.st_mode)) {
		if (ioctl(fd, BLKGETSIZE64, &bytes) < 0)
			die("%s: cannot read its size", dev);
		ioctl(fd, BLKSSZGET, &ss);
	} else
		bytes = st.st_size;
	if (!strcmp(type, "ext4"))
		ext4(bytes, label);
	else
		vfat(bytes, ss, (uint32_t)((uint64_t)part_start(&st) * 512 / ss), label);
	if (fsync(fd) < 0 || close(fd) < 0)
		die("%s: %s", dev, strerror(errno));
	return 0;
}
