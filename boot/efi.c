#include "boot.h"
#include "font.h"

typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef u64 status;
typedef void *handle;

#define ERR(s) ((s) >> 63)

struct guid {
	u32 a;
	u16 b, c;
	u8 d[8];
};

struct header {
	u64 sig;
	u32 rev, size, crc, reserved;
};

struct key {
	u16 scan, ch;
};

struct input {
	status (*reset)(struct input *, u8);
	status (*read)(struct input *, struct key *);
	void *wait;
};

struct mode {
	int max, mode, attr, col, row, visible;
};

struct output {
	status (*reset)(struct output *, u8);
	status (*print)(struct output *, const u16 *);
	void *test;
	status (*query)(struct output *, u64, u64 *, u64 *);
	status (*set_mode)(struct output *, u64);
	status (*attr)(struct output *, u64);
	status (*clear)(struct output *);
	status (*at)(struct output *, u64, u64);
	status (*cursor)(struct output *, u8);
	struct mode *mode;
};

struct boot {
	struct header h;
	void *f1[5];
	status (*alloc)(int, u64, void **);
	status (*free)(void *);
	status (*event)(u32, u64, void *, void *, void **);
	status (*timer)(void *, int, u64);
	status (*wait)(u64, void **, u64 *);
	void *signal;
	status (*close)(void *);
	void *check;
	void *f3[3];
	status (*protocol)(handle, struct guid *, void **);
	void *f4[5];
	status (*load)(u8, handle, void *, void *, u64, handle *);
	status (*run)(handle, u64 *, u16 **);
	void *f5[4];
	status (*stall)(u64);
	status (*watchdog)(u64, u64, u64, u16 *);
	void *f6[7];
	status (*locate)(struct guid *, void *, void **);
};

struct gop_info {
	u32 version, w, h, format, mask[4], stride;
};

struct gop_mode {
	u32 max, mode;
	struct gop_info *info;
	u64 size, fb, fbsize;
};

struct gop {
	void *query, *set;
	status (*blt)(struct gop *, u32 *, int, u64, u64, u64, u64, u64, u64, u64);
	struct gop_mode *mode;
};

struct runtime {
	struct header h;
	void *f1[6];
	status (*getvar)(const u16 *, struct guid *, u32 *, u64 *, void *);
	void *nextvar;
	status (*setvar)(const u16 *, struct guid *, u32, u64, void *);
	void *f2;
	void (*reset)(int, status, u64, void *);
};

struct system {
	struct header h;
	u16 *vendor;
	u32 revision;
	handle in_h;
	struct input *in;
	handle out_h;
	struct output *out;
	handle err_h;
	void *err;
	struct runtime *rt;
	struct boot *bs;
};

struct loaded {
	u32 rev;
	handle parent;
	void *st;
	handle device;
	void *path;
	void *reserved;
	u32 opt_size;
	void *opt;
};

struct file {
	u64 rev;
	status (*open)(struct file *, struct file **, const u16 *, u64, u64);
	status (*close)(struct file *);
	void *del;
	status (*read)(struct file *, u64 *, void *);
	status (*write)(struct file *, u64 *, const void *);
	status (*getpos)(struct file *, u64 *);
	status (*setpos)(struct file *, u64);
};

struct fs {
	u64 rev;
	status (*open)(struct fs *, struct file **);
};

static struct guid loaded_guid = { 0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static struct guid fs_guid = { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static struct guid global = { 0x8be4df61, 0x93ca, 0x11d2, { 0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c } };

static struct guid gop_guid = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } };
static struct gop *gop;
static int scale, cw, chh, ox, oy, crow, ccol;

static void fill(u64 x, u64 y, u64 w, u64 h, u32 color)
{
	struct gop_info *in = gop->mode->info;
	if (in->format < 2 && gop->mode->fb) {
		volatile u32 *fb = (volatile u32 *)gop->mode->fb;
		u64 i, j;
		if (in->format == 0)
			color = (color & 0xff00) | (color >> 16 & 0xff) | (color & 0xff) << 16;
		for (j = y; j < y + h && j < in->h; j++)
			for (i = x; i < x + w && i < in->w; i++)
				fb[j * in->stride + i] = color;
		return;
	}
	gop->blt(gop, &color, 0, 0, 0, x, y, w, h, 0);
}

static u32 *bg;

static void restore(u64 x, u64 y, u64 w, u64 h)
{
	struct gop_info *in = gop->mode->info;
	u64 i, j;
	if (!bg) {
		fill(x, y, w, h, 0);
		return;
	}
	if (in->format < 2 && gop->mode->fb) {
		volatile u32 *fb = (volatile u32 *)gop->mode->fb;
		for (j = y; j < y + h && j < in->h; j++)
			for (i = x; i < x + w && i < in->w; i++) {
				u32 c = bg[j * in->w + i];
				fb[j * in->stride + i] = in->format ? c : (c & 0xff00) | (c >> 16 & 0xff) | (c & 0xff) << 16;
			}
		return;
	}
	gop->blt(gop, bg, 2, x, y, x, y, w, h, (u64)in->w * 4);
}

static struct system *st;
static handle self;
static struct loaded *me;
int con_rows = 25, con_cols = 80;
const char *firmware = "UEFI";

static void wide(u16 *d, const char *s, int size)
{
	int i;
	for (i = 0; i < size - 1 && s[i]; i++)
		d[i] = (u8)s[i];
	d[i] = 0;
}

void con_clear(void)
{
	if (gop) {
		restore(0, 0, gop->mode->info->w, gop->mode->info->h);
		return;
	}
	st->out->attr(st->out, 0x07);
	st->out->clear(st->out);
}

void con_at(int row, int col)
{
	crow = row;
	ccol = col;
	if (!gop)
		st->out->at(st->out, col, row);
}

void con_text(const char *s, int bright)
{
	u16 w[160];
	if (gop) {
		u32 color = bright ? 0xffffff : 0xa0a0a0;
		for (; *s && ccol < con_cols; s++, ccol++) {
			u64 x = ox + ccol * cw, y = oy + crow * chh;
			int r, c;
			restore(x, y, cw, chh);
			if (*s <= ' ' || *s > '~')
				continue;
			for (r = 0; r < 16; r++)
				for (c = 0; c < 8; c++)
					if (font[(*s - 32) * 16 + r] & (128 >> c))
						fill(x + c * scale, y + r * scale, scale, scale, color);
		}
		return;
	}
	wide(w, s, 160);
	st->out->attr(st->out, bright ? 0x0f : 0x07);
	st->out->print(st->out, w);
}

int key_wait(int ms)
{
	struct key k;
	int waited = 0;
	for (;;) {
		if (!ERR(st->in->read(st->in, &k))) {
			if (k.scan == 1)
				return KEY_UP;
			if (k.scan == 2)
				return KEY_DOWN;
			if (k.ch == 13)
				return KEY_ENTER;
			return KEY_OTHER;
		}
		if (ms >= 0 && waited >= ms)
			return KEY_NONE;
		st->bs->stall(10000);
		waited += 10;
	}
}

void *memset(void *d, int c, unsigned long n)
{
	u8 *p = d;
	while (n--)
		*p++ = c;
	return d;
}

void *memcpy(void *d, const void *s, unsigned long n)
{
	u8 *p = d;
	const u8 *q = s;
	while (n--)
		*p++ = *q++;
	return d;
}

static struct file *open_file(const char *path)
{
	struct fs *fs;
	struct file *root, *f;
	u16 w[160];
	int i;
	wide(w, path, 160);
	for (i = 0; w[i]; i++)
		if (w[i] == '/')
			w[i] = '\\';
	if (ERR(st->bs->protocol(me->device, &fs_guid, (void **)&fs)) || ERR(fs->open(fs, &root)))
		return 0;
	if (ERR(root->open(root, &f, w, 1, 0)))
		f = 0;
	root->close(root);
	return f;
}

int file_read(const char *path, char *buf, int size)
{
	struct file *f = open_file(path);
	u64 n = size;
	if (!f)
		return -1;
	if (ERR(f->read(f, &n, buf)))
		n = 0;
	f->close(f);
	return (int)n;
}

static void backdrop(void)
{
	u32 w = gop->mode->info->w, h = gop->mode->info->h, x, y, iw, ih;
	int size = 4 + 1920 * 1080, n;
	u8 *im;
	u64 step, x0, y0;
	if (ERR(st->bs->alloc(2, size, (void **)&im)))
		return;
	n = file_read("\\EFI\\bishop\\backdrop", (char *)im, size);
	iw = n > 4 ? im[0] | im[1] << 8 : 0;
	ih = n > 4 ? im[2] | im[3] << 8 : 0;
	if (iw < 2 || ih < 2 || 4 + (u64)iw * ih != (u64)n || ERR(st->bs->alloc(2, (u64)w * h * 4, (void **)&bg))) {
		bg = 0;
		st->bs->free(im);
		return;
	}
	step = ((u64)iw << 16) / w;
	if (((u64)ih << 16) / h < step)
		step = ((u64)ih << 16) / h;
	x0 = (((u64)iw << 16) - step * w) / 2;
	y0 = (((u64)ih << 16) - step * h) / 2;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			u64 sx = x0 + step * x, sy = y0 + step * y;
			u32 px = sx >> 16, py = sy >> 16, fx = sx >> 8 & 255, fy = sy >> 8 & 255, g;
			u8 *p = im + 4 + (u64)py * iw + px;
			u32 r = px + 1 < iw, d = py + 1 < ih ? iw : 0;
			g = ((p[0] * (256 - fx) + p[r] * fx) * (256 - fy) + (p[d] * (256 - fx) + p[d + r] * fx) * fy) >> 16;
			bg[(u64)y * w + x] = (g * 246 >> 8) << 16 | g << 8 | (g * 274 >> 8 > 255 ? 255 : g * 274 >> 8);
		}
	st->bs->free(im);
}

static u16 *getvar(const char *name, u64 *size)
{
	u16 w[32];
	u64 n = 0;
	void *p;
	wide(w, name, 32);
	st->rt->getvar(w, &global, 0, &n, 0);
	if (!n || ERR(st->bs->alloc(2, n, &p)))
		return 0;
	if (ERR(st->rt->getvar(w, &global, 0, &n, p))) {
		st->bs->free(p);
		return 0;
	}
	*size = n;
	return p;
}

static void hex4(char *d, unsigned v)
{
	int i;
	for (i = 0; i < 4; i++)
		d[i] = "0123456789ABCDEF"[(v >> (12 - 4 * i)) & 15];
	d[4] = 0;
}

static int own_or_no_file(const u8 *dp, int len)
{
	int i, file = 0;
	while (len >= 4 && dp[0] != 0x7f) {
		int n = dp[2] | dp[3] << 8;
		if (n < 4 || n > len)
			break;
		if (dp[0] == 4 && dp[1] == 4) {
			file = 1;
			for (i = 4; i + 12 <= n; i += 2) {
				const char *b = "bishop";
				int j;
				for (j = 0; j < 6 && (dp[i + 2 * j] | 0x20) == b[j] && !dp[i + 2 * j + 1]; j++)
					;
				if (j == 6)
					return 1;
			}
		}
		dp += n;
		len -= n;
	}
	return !file;
}

int add_platform_entries(struct entry *e, int n, int max)
{
	u64 size, osize, *ind;
	u16 *order = getvar("BootOrder", &size), *cur = getvar("BootCurrent", &osize);
	unsigned i;
	for (i = 0; order && i < size / 2 && n < max - 3; i++) {
		char name[12] = "Boot";
		u64 len;
		u8 *opt;
		int d, k;
		if (cur && order[i] == *cur)
			continue;
		hex4(name + 4, order[i]);
		if (!(opt = (u8 *)getvar(name, &len)))
			continue;
		if ((opt[0] & 1) && len > 6) {
			u16 *desc = (u16 *)(opt + 6), fl = opt[4] | opt[5] << 8;
			for (d = 0; 6 + 2 * d + 1 < (int)len && desc[d]; d++)
				;
			if (6 + 2 * (d + 1) > (int)len)
				fl = 0;
			else if (fl > len - 6 - 2 * (d + 1))
				fl = len - 6 - 2 * (d + 1);
			if (fl && !own_or_no_file(opt + 6 + 2 * (d + 1), fl)) {
				e[n].kind = E_OTHER;
				e[n].num = order[i];
				for (k = 0; k < d && k < (int)sizeof e[n].title - 1; k++)
					e[n].title[k] = desc[k] < 128 ? desc[k] : '?';
				e[n].title[k] = 0;
				n++;
			}
		}
		st->bs->free(opt);
	}
	e[n].kind = E_REBOOT;
	scopy(e[n++].title, "Restart", 64);
	e[n].kind = E_POWEROFF;
	scopy(e[n++].title, "Power off", 64);
	if ((ind = (u64 *)getvar("OsIndicationsSupported", &size)) && (*ind & 1)) {
		e[n].kind = E_SETUP;
		scopy(e[n++].title, "UEFI firmware settings", 64);
	}
	return n;
}

static const char *run_kernel(struct entry *e)
{
	struct file *f = open_file(e->kernel);
	struct loaded *li;
	u64 size = 0, n;
	void *buf;
	handle img;
	static u16 opt[256];
	if (!f)
		return "The kernel file is missing";
	f->setpos(f, ~0ULL);
	f->getpos(f, &size);
	f->setpos(f, 0);
	if (!size || ERR(st->bs->alloc(2, size, &buf))) {
		f->close(f);
		return "Not enough memory";
	}
	n = size;
	if (ERR(f->read(f, &n, buf)) || n != size) {
		f->close(f);
		return "The kernel cannot be read";
	}
	f->close(f);
	if (ERR(st->bs->load(0, self, 0, buf, size, &img)))
		return "The firmware refused the kernel";
	st->bs->free(buf);
	wide(opt, e->options, 256);
	if (!ERR(st->bs->protocol(img, &loaded_guid, (void **)&li))) {
		li->opt = opt;
		li->opt_size = (slen(e->options) + 1) * 2;
	}
	con_clear();
	st->bs->run(img, 0, 0);
	return "The kernel stopped";
}

const char *start(struct entry *e)
{
	u16 w[16];
	if (e->kind == E_KERNEL)
		return run_kernel(e);
	if (e->kind == E_OTHER) {
		u16 num = e->num;
		wide(w, "BootNext", 16);
		if (ERR(st->rt->setvar(w, &global, 7, 2, &num)))
			return "The firmware refused the choice";
	}
	if (e->kind == E_SETUP) {
		u64 size, v = 0, *cur = (u64 *)getvar("OsIndications", &size);
		if (cur)
			v = *cur;
		v |= 1;
		wide(w, "OsIndications", 16);
		if (ERR(st->rt->setvar(w, &global, 7, 8, &v)))
			return "The firmware refused the choice";
	}
	st->rt->reset(e->kind == E_POWEROFF ? 2 : 0, 0, 0, 0);
	return "The computer did not restart";
}

static void note(const char *text)
{
	struct fs *fs;
	struct file *root, *f;
	u16 w[40];
	u64 n = slen(text);
	wide(w, "\\EFI\\bishop\\boot.log", 40);
	if (ERR(st->bs->protocol(me->device, &fs_guid, (void **)&fs)) || ERR(fs->open(fs, &root)))
		return;
	if (!ERR(root->open(root, &f, w, 0x8000000000000003ULL, 0))) {
		f->write(f, &n, text);
		f->close(f);
	}
	root->close(root);
}

static void num(char *d, u64 v)
{
	char t[24];
	int n = 0;
	do
		t[n++] = '0' + v % 10;
	while (v /= 10);
	while (*d)
		d++;
	while (n)
		*d++ = t[--n];
	*d = 0;
}

static void add(char *d, const char *s)
{
	while (*d)
		d++;
	while ((*d++ = *s++))
		;
}

status efi_main(handle img, struct system *s)
{
	u64 c, r;
	st = s;
	self = img;
	if (ERR(st->bs->protocol(img, &loaded_guid, (void **)&me)))
		return 1;
	st->bs->watchdog(0, 0, 0, 0);
	{
		struct key k;
		st->in->reset(st->in, 0);
		while (!ERR(st->in->read(st->in, &k)))
			;
	}
	if (ERR(st->bs->protocol(st->out_h, &gop_guid, (void **)&gop)) || !gop)
		st->bs->locate(&gop_guid, 0, (void **)&gop);
	{
		static char log[200];
		add(log, gop ? "graphics " : "no graphics\n");
		if (gop && gop->mode && gop->mode->info) {
			num(log, gop->mode->info->w);
			add(log, "x");
			num(log, gop->mode->info->h);
			add(log, " format ");
			num(log, gop->mode->info->format);
			add(log, " stride ");
			num(log, gop->mode->info->stride);
			add(log, gop->mode->fb ? " framebuffer\n" : " no framebuffer\n");
		}
		note(log);
	}
	if (gop && gop->mode && gop->mode->info &&
	    gop->mode->info->w >= 320 && gop->mode->info->h >= 200) {
		u32 w = gop->mode->info->w, h = gop->mode->info->h;
		scale = w >= 2560 && h >= 1600 ? 2 : 1;
		cw = 8 * scale;
		chh = 16 * scale;
		con_cols = w / cw;
		con_rows = h / chh;
		ox = (w - con_cols * cw) / 2;
		oy = (h - con_rows * chh) / 2;
		backdrop();
		menu();
		return 0;
	}
	gop = 0;
	st->out->reset(st->out, 0);
	if (ERR(st->out->set_mode(st->out, st->out->mode->mode < 0 ? 0 : st->out->mode->mode)))
		st->out->set_mode(st->out, 0);
	st->out->cursor(st->out, 0);
	if (!ERR(st->out->query(st->out, st->out->mode->mode, &c, &r))) {
		con_cols = c;
		con_rows = r;
	}
	menu();
	return 0;
}
