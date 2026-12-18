#include "boot.h"

typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

struct regs {
	u32 eax, ebx, ecx, edx, esi, edi, ebp;
	u16 es, pad;
	u32 flags;
};

void bios_int(int n, struct regs *r);
void linux_jump(void);
extern u8 boot_drive;

static u8 *at(u32 a)
{
	__asm__("" : "+r"(a));
	return (u8 *)a;
}

#define BOUNCE at(0x60000)
#define TEMP at(0x1000000)
#define SETUP at(0x20000)
#define KERNEL at(0x100000)

int con_rows = 25, con_cols = 80;
const char *firmware = "BIOS";
static int crow, ccol;
static u32 part, fat_lba, root_lba, root_secs, data_lba, root_clus, spc;
static int fat32;
static u8 sec[512];
static struct {
	u8 size, zero;
	u16 count, off, seg;
	u64 lba;
} dap;

void *memset(void *d, int c, unsigned long n);
void *memcpy(void *d, const void *s, unsigned long n);

static u32 rd16(const u8 *p)
{
	return p[0] | p[1] << 8;
}

static u32 rd32(const u8 *p)
{
	return rd16(p) | rd16(p + 2) << 16;
}

void con_clear(void)
{
	struct regs r = { 0 };
	r.eax = 0x0003;
	bios_int(0x10, &r);
	r.eax = 0x0100;
	r.ecx = 0x2000;
	bios_int(0x10, &r);
	crow = ccol = 0;
}

void con_at(int row, int col)
{
	crow = row;
	ccol = col;
}

void con_text(const char *s, int bright)
{
	struct regs r = { 0 };
	int n = slen(s);
	if (!n)
		return;
	r.eax = 0x1300;
	r.ebx = bright ? 0x0f : 0x07;
	r.ecx = n;
	r.edx = crow << 8 | ccol;
	r.ebp = (u32)s;
	bios_int(0x10, &r);
	ccol += n;
}

int key_wait(int ms)
{
	volatile u32 *ticks = (volatile u32 *)at(0x46c);
	u32 t0 = *ticks, lim = ms < 0 ? 0 : (u32)ms / 55 + 1;
	struct regs r;
	for (;;) {
		memset(&r, 0, sizeof r);
		r.eax = 0x0100;
		bios_int(0x16, &r);
		if (!(r.flags & 0x40)) {
			r.eax = 0;
			bios_int(0x16, &r);
			if ((r.eax >> 8 & 0xff) == 0x48)
				return KEY_UP;
			if ((r.eax >> 8 & 0xff) == 0x50)
				return KEY_DOWN;
			if ((r.eax & 0xff) == 13)
				return KEY_ENTER;
			return KEY_OTHER;
		}
		if (ms >= 0 && *ticks - t0 >= lim)
			return KEY_NONE;
		__asm__ volatile("hlt");
	}
}

static int disk(u64 lba, int n)
{
	struct regs r = { 0 };
	dap.size = 16;
	dap.count = n;
	dap.off = 0;
	dap.seg = 0x6000;
	dap.lba = lba;
	r.eax = 0x4200;
	r.edx = boot_drive;
	r.esi = (u32)&dap;
	bios_int(0x13, &r);
	return r.flags & 1 ? -1 : 0;
}

static int sector(u64 lba)
{
	if (disk(lba, 1) < 0)
		return -1;
	memcpy(sec, BOUNCE, 512);
	return 0;
}

static int find_esp(void)
{
	static const u8 esp[16] = { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b };
	u32 i, j, n, size;
	u64 lba;
	if (sector(0) < 0)
		return -1;
	if (sec[450] != 0xee) {
		for (i = 0; i < 4; i++)
			if (sec[446 + 16 * i + 4] == 0xef) {
				part = rd32(sec + 446 + 16 * i + 8);
				return 0;
			}
		return -1;
	}
	if (sector(1) < 0)
		return -1;
	lba = rd32(sec + 72);
	n = rd32(sec + 80);
	size = rd32(sec + 84);
	if (size < 128 || size > 512)
		return -1;
	for (i = 0; i < n; i++) {
		if (sector(lba + i * size / 512) < 0)
			return -1;
		for (j = 0; j < 16 && sec[(i * size) % 512 + j] == esp[j]; j++)
			;
		if (j == 16) {
			part = rd32(sec + (i * size) % 512 + 32);
			return 0;
		}
	}
	return -1;
}

static int mount_fat(void)
{
	u32 rsv, nfats, ents, total, fatsz, clusters;
	if (sector(part) < 0 || rd16(sec + 11) != 512)
		return -1;
	spc = sec[13];
	rsv = rd16(sec + 14);
	nfats = sec[16];
	ents = rd16(sec + 17);
	total = rd16(sec + 19) ? rd16(sec + 19) : rd32(sec + 32);
	fatsz = rd16(sec + 22) ? rd16(sec + 22) : rd32(sec + 36);
	if (!spc || spc > 64)
		return -1;
	fat_lba = part + rsv;
	root_lba = fat_lba + nfats * fatsz;
	root_secs = (ents * 32 + 511) / 512;
	data_lba = root_lba + root_secs;
	clusters = (total - (data_lba - part)) / spc;
	fat32 = clusters >= 65525;
	root_clus = fat32 ? rd32(sec + 44) : 0;
	return clusters < 4085 ? -1 : 0;
}

static u32 next(u32 c)
{
	u32 off = c * (fat32 ? 4 : 2);
	if (sector(fat_lba + off / 512) < 0)
		return 0x0ffffff7;
	if (fat32)
		return rd32(sec + off % 512) & 0x0fffffff;
	c = rd16(sec + off % 512);
	return c >= 0xfff7 ? c | 0x0fff0000 : c;
}

static int last(u32 c)
{
	return c < 2 || c >= 0x0ffffff7;
}

static int short_name(const char *s, int n, u8 *out)
{
	int i, j = 0, dot = 0;
	for (i = 0; i < 11; i++)
		out[i] = ' ';
	for (i = 0; i < n; i++) {
		char c = s[i];
		if (c == '.') {
			if (dot++)
				return -1;
			j = 8;
			continue;
		}
		if (c >= 'a' && c <= 'z')
			c -= 32;
		if ((!dot && j >= 8) || j >= 11)
			return -1;
		out[j++] = c;
	}
	return 0;
}

static int lookup(const char *path, u32 *clus, u32 *size)
{
	u32 dir = root_clus, lba, left, i;
	int root = !fat32, n;
	u8 want[11];
	for (;;) {
		while (*path == '\\' || *path == '/')
			path++;
		for (n = 0; path[n] && path[n] != '\\' && path[n] != '/'; n++)
			;
		if (!n || short_name(path, n, want) < 0)
			return -1;
		path += n;
		lba = root ? root_lba : data_lba + (dir - 2) * spc;
		left = root ? root_secs : spc;
		for (;;) {
			if (!left) {
				if (root || last(dir = next(dir)))
					return -1;
				lba = data_lba + (dir - 2) * spc;
				left = spc;
			}
			if (sector(lba++) < 0)
				return -1;
			left--;
			for (i = 0; i < 512; i += 32) {
				u8 *e = sec + i;
				int k;
				if (!e[0])
					return -1;
				if (e[0] == 0xe5 || (e[11] & 0x08))
					continue;
				for (k = 0; k < 11 && e[k] == want[k]; k++)
					;
				if (k < 11)
					continue;
				*clus = rd16(e + 26) | rd16(e + 20) << 16;
				*size = rd32(e + 28);
				while (*path == '\\' || *path == '/')
					path++;
				if (!*path)
					return e[11] & 0x10 ? -1 : 0;
				if (!(e[11] & 0x10))
					return -1;
				dir = *clus;
				root = 0;
				goto found;
			}
		}
found:;
	}
}

static int read_path(const char *path, u8 *dst, u32 max, u32 *got)
{
	u32 c, size, done = 0, chunk = spc * 512, n;
	if (lookup(path, &c, &size) < 0)
		return -1;
	if (size > max)
		return -1;
	while (done < size) {
		if (last(c) || disk(data_lba + (c - 2) * spc, spc) < 0)
			return -1;
		n = size - done < chunk ? size - done : chunk;
		memcpy(dst + done, BOUNCE, n);
		done += n;
		c = next(c);
	}
	*got = size;
	return 0;
}

int file_read(const char *path, char *buf, int size)
{
	u32 got;
	return read_path(path, (u8 *)buf, size, &got) < 0 ? -1 : (int)got;
}

int add_platform_entries(struct entry *e, int n, int max)
{
	if (n > max - 2)
		n = max - 2;
	e[n].kind = E_REBOOT;
	scopy(e[n++].title, "Restart", 64);
	e[n].kind = E_POWEROFF;
	scopy(e[n++].title, "Power off", 64);
	return n;
}

const char *start(struct entry *e)
{
	struct regs r = { 0 };
	u32 size, setup, n;
	u8 *h;
	if (e->kind == E_REBOOT) {
		__asm__ volatile("outb %%al, $0x64" : : "a"(0xfe));
		return "The computer did not restart";
	}
	if (e->kind == E_POWEROFF) {
		r.eax = 0x5301;
		bios_int(0x15, &r);
		memset(&r, 0, sizeof r);
		r.eax = 0x530e;
		r.ecx = 0x0102;
		bios_int(0x15, &r);
		memset(&r, 0, sizeof r);
		r.eax = 0x5307;
		r.ebx = 1;
		r.ecx = 3;
		bios_int(0x15, &r);
		return "This computer cannot be powered off from here";
	}
	if (e->kind != E_KERNEL)
		return "Not available with a BIOS";
	con_clear();
	con_text("Loading Bishop...", 0);
	if (read_path(e->kernel, TEMP, 0x4000000, &size) < 0)
		return "The kernel file cannot be read";
	if (size < 1024 || rd32(TEMP + 0x202) != 0x53726448 || rd16(TEMP + 0x206) < 0x0202 || !(TEMP[0x211] & 1))
		return "This file is not a Linux kernel";
	setup = TEMP[0x1f1] ? TEMP[0x1f1] : 4;
	n = (setup + 1) * 512;
	if (n >= size || n > 0xde00)
		return "This file is not a Linux kernel";
	memcpy(SETUP, TEMP, n);
	memcpy(KERNEL, TEMP + n, size - n);
	h = SETUP;
	h[0x210] = 0xff;
	h[0x211] |= 0x80;
	h[0x224] = 0x00;
	h[0x225] = 0xde;
	n = slen(e->options);
	memcpy(SETUP + 0xe000, e->options, n + 1);
	h[0x228] = 0x00;
	h[0x229] = 0xe0;
	h[0x22a] = 0x02;
	h[0x22b] = 0x00;
	h[0x1fa] = 0xff;
	h[0x1fb] = 0xff;
	linux_jump();
	return "The kernel did not start";
}

void bios_main(void)
{
	if (find_esp() < 0 || mount_fat() < 0) {
		con_clear();
		con_text("Bishop: no boot partition was found on this disk", 1);
		for (;;)
			__asm__ volatile("hlt");
	}
	menu();
}
