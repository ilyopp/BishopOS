#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *prog = "zstd";
static int to_stdout, force, remove_src, quiet, test, status, long_window;
static jmp_buf fail_jmp;
static char fail_msg[512];
static const char *cur_name;

static void fail(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(fail_msg, sizeof fail_msg, fmt, ap);
	va_end(ap);
	longjmp(fail_jmp, 1);
}

static void corrupt(void)
{
	fail("%s : Decoding error (36) : Data corruption detected ", cur_name);
}

static void warnx(const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	if (!quiet)
		dprintf(2, "%s: %s\n", prog, msg);
	if (!status)
		status = 2;
}

typedef uint64_t __attribute__((may_alias, aligned(1))) u64_any;

static uint64_t load64(const unsigned char *p)
{
	return *(const u64_any *)p;
}

static int in_fd, out_fd;
static unsigned char inbuf[1 << 16];
static unsigned char *ip, *iend;

static int reload(void)
{
	ssize_t n;
	do
		n = read(in_fd, inbuf, sizeof inbuf);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		fail("zstd: %s: Read error: %s", cur_name, strerror(errno));
	ip = inbuf;
	iend = inbuf + n;
	return n > 0;
}

static int getbyte(void)
{
	if (ip == iend && !reload())
		return -1;
	return *ip++;
}

static void premature(void)
{
	fail("%s : Read error (39) : premature end ", cur_name);
}

static int byte(void)
{
	int c = getbyte();
	if (c < 0)
		premature();
	return c;
}

static void get(unsigned char *p, size_t n)
{
	while (n) {
		size_t c;
		if (ip == iend && !reload())
			premature();
		c = iend - ip;
		if (c > n)
			c = n;
		memcpy(p, ip, c);
		ip += c;
		p += c;
		n -= c;
	}
}

#define P1 11400714785074694791ull
#define P2 14029467366897019727ull
#define P3 1609587929392839161ull
#define P4 9650029242287828579ull
#define P5 2870177450012600261ull

static uint64_t rotl(uint64_t x, int r)
{
	return x << r | x >> (64 - r);
}

static uint64_t xround(uint64_t acc, uint64_t in)
{
	return rotl(acc + in * P2, 31) * P1;
}

static struct {
	uint64_t v[4], total;
	unsigned char buf[32];
	size_t n;
} xx;

static void xx_init(void)
{
	xx.v[0] = P1 + P2;
	xx.v[1] = P2;
	xx.v[2] = 0;
	xx.v[3] = -P1;
	xx.total = 0;
	xx.n = 0;
}

static void xx_stripe(const unsigned char *p)
{
	int i;
	for (i = 0; i < 4; i++)
		xx.v[i] = xround(xx.v[i], load64(p + 8 * i));
}

static void xx_update(const unsigned char *p, size_t n)
{
	xx.total += n;
	if (xx.n) {
		size_t c = 32 - xx.n;
		if (c > n)
			c = n;
		memcpy(xx.buf + xx.n, p, c);
		xx.n += c;
		p += c;
		n -= c;
		if (xx.n < 32)
			return;
		xx_stripe(xx.buf);
		xx.n = 0;
	}
	while (n >= 32) {
		xx_stripe(p);
		p += 32;
		n -= 32;
	}
	memcpy(xx.buf, p, n);
	xx.n = n;
}

static uint64_t xx_digest(void)
{
	uint64_t h;
	size_t i = 0;
	int k;
	if (xx.total >= 32) {
		h = rotl(xx.v[0], 1) + rotl(xx.v[1], 7) + rotl(xx.v[2], 12) + rotl(xx.v[3], 18);
		for (k = 0; k < 4; k++)
			h = (h ^ xround(0, xx.v[k])) * P1 + P4;
	} else {
		h = P5;
	}
	h += xx.total;
	for (; i + 8 <= xx.n; i += 8)
		h = rotl(h ^ xround(0, load64(xx.buf + i)), 27) * P1 + P4;
	if (i + 4 <= xx.n) {
		uint32_t w = xx.buf[i] | xx.buf[i + 1] << 8 | xx.buf[i + 2] << 16 | (uint32_t)xx.buf[i + 3] << 24;
		h = rotl(h ^ w * P1, 23) * P2 + P3;
		i += 4;
	}
	for (; i < xx.n; i++)
		h = rotl(h ^ xx.buf[i] * P5, 11) * P1;
	h ^= h >> 33;
	h *= P2;
	h ^= h >> 29;
	h *= P3;
	h ^= h >> 32;
	return h;
}

static void write_all(const unsigned char *p, size_t n)
{
	while (n) {
		ssize_t w = write(out_fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			fail("zstd: %s: Write error: %s", out_fd == 1 ? "stdout" : cur_name, strerror(errno));
		}
		p += w;
		n -= w;
	}
}

#define BMAX (1 << 17)
static unsigned char *win;
static size_t wsize, wcap, op, ofl;
static int checksum;

static void out_flush(void)
{
	if (op > ofl) {
		if (checksum)
			xx_update(win + ofl, op - ofl);
		if (out_fd >= 0)
			write_all(win + ofl, op - ofl);
		ofl = op;
	}
}

static void out_room(void)
{
	if (op + BMAX <= wcap)
		return;
	out_flush();
	memmove(win, win + op - wsize, wsize);
	op = ofl = wsize;
}

struct bits {
	const unsigned char *src;
	long long pos;
};

static void bits_init(struct bits *b, const unsigned char *src, size_t len)
{
	int hb = 7;
	if (!len || !src[len - 1])
		corrupt();
	while (!(src[len - 1] >> hb))
		hb--;
	b->src = src;
	b->pos = (long long)(len - 1) * 8 + hb;
}

static uint64_t bits_read(struct bits *b, int n)
{
	long long p = b->pos - n;
	uint64_t v;
	if (!n)
		return 0;
	b->pos = p;
	if (p >= 0) {
		v = load64(b->src + (p >> 3)) >> (p & 7);
		return v & ((1ull << n) - 1);
	}
	if (p + n <= 0)
		return 0;
	v = load64(b->src) & ((1ull << (p + n)) - 1);
	return v << -p;
}

static uint64_t bits_peek(struct bits *b, int n)
{
	long long save = b->pos;
	uint64_t v = bits_read(b, n);
	b->pos = save;
	return v;
}

struct fse_entry {
	uint16_t base;
	uint8_t sym, nb;
};

struct fse {
	int log;
	struct fse_entry t[1 << 9];
};

static int highbit(uint32_t v)
{
	int n = 0;
	while (v >>= 1)
		n++;
	return n;
}

static void fse_build(struct fse *f, const short *norm, int nsym, int log)
{
	int size = 1 << log, high = size - 1, s, i, pos = 0, step = (size >> 1) + (size >> 3) + 3;
	uint16_t next[64];
	for (s = 0; s < nsym; s++) {
		if (norm[s] == -1) {
			f->t[high--].sym = s;
			next[s] = 1;
		} else {
			next[s] = norm[s];
		}
	}
	for (s = 0; s < nsym; s++)
		for (i = 0; i < norm[s]; i++) {
			f->t[pos].sym = s;
			do
				pos = (pos + step) & (size - 1);
			while (pos > high);
		}
	if (pos)
		corrupt();
	for (i = 0; i < size; i++) {
		int n = next[f->t[i].sym]++, nb = log - highbit(n);
		f->t[i].nb = nb;
		f->t[i].base = (n << nb) - size;
	}
	f->log = log;
}

static size_t read_ncount(const unsigned char *p, size_t len, short *norm, int maxsym, int maxlog, int *nsym, int *log)
{
	size_t bitpos = 0;
	int al, remaining, threshold, nb, s = 0, prev0 = 0;
#define RD(n) ((bitpos >> 3) + 8 <= len + 8 ? (unsigned)((load64(p + (bitpos >> 3)) >> (bitpos & 7)) & ((1ull << (n)) - 1)) : 0)
	if (len < 1)
		corrupt();
	al = (p[0] & 15) + 5;
	bitpos = 4;
	if (al > maxlog)
		corrupt();
	remaining = (1 << al) + 1;
	threshold = 1 << al;
	nb = al + 1;
	while (remaining > 1 && s <= maxsym) {
		int count, max;
		unsigned v;
		if (prev0) {
			unsigned r;
			do {
				unsigned k;
				r = RD(2);
				bitpos += 2;
				for (k = 0; k < r && s <= maxsym; k++)
					norm[s++] = 0;
			} while (r == 3);
			if (s > maxsym)
				corrupt();
		}
		max = (2 * threshold - 1) - remaining;
		v = RD(nb);
		if ((int)(v & (threshold - 1)) < max) {
			count = v & (threshold - 1);
			bitpos += nb - 1;
		} else {
			count = v & (2 * threshold - 1);
			if (count >= threshold)
				count -= max;
			bitpos += nb;
		}
		count--;
		remaining -= count < 0 ? -count : count;
		norm[s++] = count;
		prev0 = !count;
		while (remaining < threshold) {
			nb--;
			threshold >>= 1;
		}
		if ((bitpos >> 3) > len)
			corrupt();
	}
#undef RD
	if (remaining != 1 || s > maxsym + 1)
		corrupt();
	*nsym = s;
	*log = al;
	return (bitpos + 7) >> 3;
}

static unsigned char huf_sym[1 << 11], huf_nb[1 << 11];
static int huf_log, huf_ready;

static size_t huf_read(const unsigned char *p, size_t len)
{
	unsigned char w[256];
	int n, i, rank_count[13] = { 0 }, rank_start[13];
	uint32_t total = 0;
	size_t used;
	if (len < 1)
		corrupt();
	if (p[0] >= 128) {
		n = p[0] - 127;
		used = 1 + (n + 1) / 2;
		if (used > len)
			corrupt();
		for (i = 0; i < n; i++)
			w[i] = i & 1 ? p[1 + i / 2] & 15 : p[1 + i / 2] >> 4;
	} else {
		short norm[16];
		int nsym, log;
		struct fse f;
		struct bits b;
		size_t hl;
		uint16_t s1, s2;
		used = 1 + p[0];
		if (used > len || !p[0])
			corrupt();
		hl = read_ncount(p + 1, p[0], norm, 15, 6, &nsym, &log);
		if (hl >= p[0])
			corrupt();
		fse_build(&f, norm, nsym, log);
		bits_init(&b, p + 1 + hl, p[0] - hl);
		s1 = bits_read(&b, log);
		s2 = bits_read(&b, log);
		n = 0;
		for (;;) {
			if (n > 253)
				corrupt();
			w[n++] = f.t[s1].sym;
			s1 = f.t[s1].base + bits_read(&b, f.t[s1].nb);
			if (b.pos < 0) {
				w[n++] = f.t[s2].sym;
				break;
			}
			w[n++] = f.t[s2].sym;
			s2 = f.t[s2].base + bits_read(&b, f.t[s2].nb);
			if (b.pos < 0) {
				w[n++] = f.t[s1].sym;
				break;
			}
		}
	}
	for (i = 0; i < n; i++) {
		if (w[i] > 11)
			corrupt();
		if (w[i])
			total += 1u << (w[i] - 1);
	}
	if (!total)
		corrupt();
	huf_log = highbit(total) + 1;
	if (huf_log > 11)
		corrupt();
	{
		uint32_t rest = (1u << huf_log) - total;
		if (rest & (rest - 1))
			corrupt();
		w[n++] = highbit(rest) + 1;
	}
	for (i = 0; i < n; i++)
		rank_count[w[i]]++;
	rank_start[1] = 0;
	for (i = 1; i < 12; i++)
		rank_start[i + 1] = rank_start[i] + (rank_count[i] << (i - 1));
	for (i = 0; i < n; i++) {
		int wt = w[i], len2, k;
		if (!wt)
			continue;
		len2 = 1 << (wt - 1);
		for (k = 0; k < len2; k++) {
			huf_sym[rank_start[wt] + k] = i;
			huf_nb[rank_start[wt] + k] = huf_log + 1 - wt;
		}
		rank_start[wt] += len2;
	}
	huf_ready = 1;
	return used;
}

static void huf_stream(const unsigned char *p, size_t len, unsigned char *out, size_t n)
{
	struct bits b;
	bits_init(&b, p, len);
	while (n--) {
		unsigned v = bits_peek(&b, huf_log);
		*out++ = huf_sym[v];
		b.pos -= huf_nb[v];
	}
	if (b.pos)
		corrupt();
}

static unsigned char lits[BMAX + 64];
static size_t nlits;

static size_t literals(const unsigned char *p, size_t len)
{
	int type, sf, streams = 4;
	size_t regen, comp, hs, total;
	if (len < 1)
		corrupt();
	type = p[0] & 3;
	sf = p[0] >> 2 & 3;
	if (type < 2) {
		if (sf == 0 || sf == 2) {
			regen = p[0] >> 3;
			hs = 1;
		} else if (sf == 1) {
			if (len < 2)
				corrupt();
			regen = (p[0] >> 4) + (p[1] << 4);
			hs = 2;
		} else {
			if (len < 3)
				corrupt();
			regen = (p[0] >> 4) + (p[1] << 4) + ((size_t)p[2] << 12);
			hs = 3;
		}
		if (regen > BMAX)
			corrupt();
		if (type == 0) {
			if (hs + regen > len)
				corrupt();
			memcpy(lits, p + hs, regen);
			nlits = regen;
			return hs + regen;
		}
		if (hs + 1 > len)
			corrupt();
		memset(lits, p[hs], regen);
		nlits = regen;
		return hs + 1;
	}
	if (sf == 0 || sf == 1) {
		uint32_t h;
		if (len < 3)
			corrupt();
		h = p[0] | p[1] << 8 | p[2] << 16;
		regen = h >> 4 & 1023;
		comp = h >> 14 & 1023;
		hs = 3;
		if (!sf)
			streams = 1;
	} else if (sf == 2) {
		uint32_t h;
		if (len < 4)
			corrupt();
		h = p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
		regen = h >> 4 & 16383;
		comp = h >> 18 & 16383;
		hs = 4;
	} else {
		uint64_t h;
		if (len < 5)
			corrupt();
		h = p[0] | p[1] << 8 | p[2] << 16 | (uint64_t)p[3] << 24 | (uint64_t)p[4] << 32;
		regen = h >> 4 & 262143;
		comp = h >> 22 & 262143;
		hs = 5;
	}
	if (regen > BMAX || hs + comp > len)
		corrupt();
	total = hs + comp;
	p += hs;
	if (type == 2) {
		size_t t = huf_read(p, comp);
		p += t;
		comp -= t;
	} else if (!huf_ready) {
		corrupt();
	}
	if (streams == 1) {
		huf_stream(p, comp, lits, regen);
	} else {
		size_t s1, s2, s3, s4, q = (regen + 3) / 4;
		if (comp < 10 || regen < 6 || regen < 3 * q)
			corrupt();
		s1 = p[0] | p[1] << 8;
		s2 = p[2] | p[3] << 8;
		s3 = p[4] | p[5] << 8;
		if (s1 + s2 + s3 + 6 > comp)
			corrupt();
		s4 = comp - 6 - s1 - s2 - s3;
		huf_stream(p + 6, s1, lits, q);
		huf_stream(p + 6 + s1, s2, lits + q, q);
		huf_stream(p + 6 + s1 + s2, s3, lits + 2 * q, q);
		huf_stream(p + 6 + s1 + s2 + s3, s4, lits + 3 * q, regen - 3 * q);
	}
	nlits = regen;
	return total;
}

static const uint32_t ll_base[36] = { 0,  1,  2,  3,  4,  5,  6,   7,   8,   9,   10,   11,   12,   13,   14,   15,   16,    18,
				      20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536 };
static const uint8_t ll_bits[36] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
				     1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const uint32_t ml_base[53] = { 3,  4,  5,  6,  7,  8,  9,  10, 11, 12,  13,  14,  15,   16,   17,   18,   19,    20,
				      21, 22, 23, 24, 25, 26, 27, 28, 29, 30,  31,  32,  33,   34,   35,   37,   39,    41,
				      43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539 };
static const uint8_t ml_bits[53] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
				     0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const short ll_def[36] = { 4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2,
				  2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1 };
static const short ml_def[53] = { 1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
				  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1 };
static const short of_def[29] = { 1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1,
				  1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1 };

static struct fse tll, tml, tof;
static int have_ll, have_ml, have_of;
static size_t rep[3];

static size_t table(struct fse *f, int *have, int mode, const unsigned char *p, size_t len, const short *def,
		    int ndef, int deflog, int maxsym, int maxlog)
{
	short norm[64];
	int nsym, log;
	size_t used;
	switch (mode) {
	case 0:
		fse_build(f, def, ndef, deflog);
		*have = 1;
		return 0;
	case 1:
		if (len < 1 || p[0] > maxsym)
			corrupt();
		f->log = 0;
		f->t[0].sym = p[0];
		f->t[0].nb = 0;
		f->t[0].base = 0;
		*have = 1;
		return 1;
	case 2:
		used = read_ncount(p, len, norm, maxsym, maxlog, &nsym, &log);
		if (used > len)
			corrupt();
		fse_build(f, norm, nsym, log);
		*have = 1;
		return used;
	default:
		if (!*have)
			corrupt();
		return 0;
	}
}

static unsigned long long frame_out, all_out;

static void sequences(const unsigned char *p, size_t len)
{
	size_t nseq, i, lit = 0;
	int modes;
	struct bits b;
	uint16_t sll, sof, sml;
	if (len < 1)
		corrupt();
	nseq = p[0];
	if (nseq < 128) {
		p++;
		len--;
	} else if (nseq < 255) {
		if (len < 2)
			corrupt();
		nseq = ((nseq - 128) << 8) + p[1];
		p += 2;
		len -= 2;
	} else {
		if (len < 3)
			corrupt();
		nseq = p[1] + (p[2] << 8) + 0x7f00;
		p += 3;
		len -= 3;
	}
	if (!nseq) {
		if (len)
			corrupt();
		goto rest;
	}
	if (len < 1)
		corrupt();
	modes = *p++;
	len--;
	if (modes & 3)
		corrupt();
	{
		size_t u;
		u = table(&tll, &have_ll, modes >> 6, p, len, ll_def, 36, 6, 35, 9);
		p += u;
		len -= u;
		u = table(&tof, &have_of, modes >> 4 & 3, p, len, of_def, 29, 5, 31, 8);
		p += u;
		len -= u;
		u = table(&tml, &have_ml, modes >> 2 & 3, p, len, ml_def, 53, 6, 52, 9);
		p += u;
		len -= u;
	}
	bits_init(&b, p, len);
	sll = bits_read(&b, tll.log);
	sof = bits_read(&b, tof.log);
	sml = bits_read(&b, tml.log);
	for (i = 0; i < nseq; i++) {
		int llc = tll.t[sll].sym, mlc = tml.t[sml].sym, ofc = tof.t[sof].sym;
		size_t ll, ml, off, ofv;
		unsigned char *d, *s;
		if (ofc > 31 || llc > 35 || mlc > 52)
			corrupt();
		ofv = ((size_t)1 << ofc) + bits_read(&b, ofc);
		ml = ml_base[mlc] + bits_read(&b, ml_bits[mlc]);
		ll = ll_base[llc] + bits_read(&b, ll_bits[llc]);
		if (ofv > 3) {
			off = ofv - 3;
			rep[2] = rep[1];
			rep[1] = rep[0];
			rep[0] = off;
		} else {
			size_t idx = ofv - 1 + !ll;
			if (!idx) {
				off = rep[0];
			} else {
				off = idx == 3 ? rep[0] - 1 : rep[idx];
				if (!off)
					corrupt();
				if (idx > 1)
					rep[2] = rep[1];
				rep[1] = rep[0];
				rep[0] = off;
			}
		}
		if (i + 1 < nseq) {
			sll = tll.t[sll].base + bits_read(&b, tll.t[sll].nb);
			sml = tml.t[sml].base + bits_read(&b, tml.t[sml].nb);
			sof = tof.t[sof].base + bits_read(&b, tof.t[sof].nb);
		}
		if (b.pos < 0 || ll > nlits - lit || op + ll + ml > wcap)
			corrupt();
		memcpy(win + op, lits + lit, ll);
		op += ll;
		lit += ll;
		frame_out += ll;
		if (off > op || off > frame_out)
			corrupt();
		d = win + op;
		s = d - off;
		op += ml;
		frame_out += ml;
		if (off >= 8) {
			size_t k;
			for (k = 0; k < ml; k += 8)
				*(u64_any *)(d + k) = *(const u64_any *)(s + k);
		} else {
			while (ml--)
				*d++ = *s++;
		}
	}
	if (b.pos)
		corrupt();
rest:
	if (op + nlits - lit > wcap)
		corrupt();
	memcpy(win + op, lits + lit, nlits - lit);
	op += nlits - lit;
	frame_out += nlits - lit;
}

static unsigned char block[BMAX + 16];

static void frame(void)
{
	int fhd = byte(), fcs_flag = fhd >> 6, single = fhd >> 5 & 1, did = fhd & 3, i, last;
	unsigned long long window = 0, fcs = 0;
	size_t bmax;
	static const int fcs_len[4] = { 0, 2, 4, 8 }, did_len[4] = { 0, 1, 2, 4 };
	if (fhd & 8)
		corrupt();
	checksum = fhd >> 2 & 1;
	if (!single) {
		int wd = byte(), exp = wd >> 3;
		window = 1ull << (10 + exp);
		window += (window >> 3) * (wd & 7);
	}
	{
		uint32_t id = 0;
		for (i = 0; i < did_len[did]; i++)
			id |= (uint32_t)byte() << (8 * i);
		if (id)
			fail("%s : Decoding error (36) : Dictionary mismatch ", cur_name);
	}
	{
		int n = fcs_len[fcs_flag] ? fcs_len[fcs_flag] : single;
		for (i = 0; i < n; i++)
			fcs |= (unsigned long long)byte() << (8 * i);
		if (n == 2)
			fcs += 256;
	}
	if (single)
		window = fcs;
	if (window > (long_window ? 1ull << 31 : 1ull << 27))
		fail("%s : Decoding error (36) : Frame requires too much memory for decoding ", cur_name);
	bmax = window < BMAX ? window : BMAX;
	wsize = window;
	{
		size_t extra = wsize < 2 * BMAX ? 2 * BMAX : wsize > (64u << 20) ? (64u << 20) : wsize;
		if (wsize + extra > wcap) {
			free(win);
			wcap = wsize + extra;
		win = malloc(wcap + 32);
		if (!win) {
			wcap = 0;
			fail("zstd: %s: Allocation error : not enough memory", cur_name);
			}
		}
	}
	op = ofl = 0;
	frame_out = 0;
	rep[0] = 1;
	rep[1] = 4;
	rep[2] = 8;
	have_ll = have_ml = have_of = huf_ready = 0;
	if (checksum)
		xx_init();
	do {
		uint32_t bh = byte();
		size_t size;
		int type;
		bh |= byte() << 8;
		bh |= (uint32_t)byte() << 16;
		last = bh & 1;
		type = bh >> 1 & 3;
		size = bh >> 3;
		out_room();
		if (type == 0) {
			if (size > bmax)
				corrupt();
			get(win + op, size);
			op += size;
			frame_out += size;
		} else if (type == 1) {
			if (size > bmax)
				corrupt();
			memset(win + op, byte(), size);
			op += size;
			frame_out += size;
		} else if (type == 2) {
			size_t used;
			unsigned long long before = frame_out;
			if (size > bmax)
				corrupt();
			get(block, size);
			memset(block + size, 0, 16);
			used = literals(block, size);
			sequences(block + used, size - used);
			if (frame_out - before > bmax)
				corrupt();
		} else {
			corrupt();
		}
	} while (!last);
	out_flush();
	all_out += frame_out;
	if ((fcs_flag || single) && fcs != frame_out)
		corrupt();
	if (checksum) {
		unsigned char c[4];
		uint32_t want;
		get(c, 4);
		want = c[0] | c[1] << 8 | c[2] << 16 | (uint32_t)c[3] << 24;
		if (want != (uint32_t)xx_digest())
			fail("%s : Decoding error (36) : Restored data doesn't match checksum ", cur_name);
	}
}

static void unzstd(void)
{
	int first = 1;
	ip = iend = inbuf;
	all_out = 0;
	for (;;) {
		uint32_t magic = 0;
		int i, c = getbyte();
		if (c < 0) {
			if (first)
				fail("zstd: %s: unsupported format ", cur_name);
			return;
		}
		magic = c;
		for (i = 1; i < 4; i++) {
			c = getbyte();
			if (c < 0) {
				if (first)
					fail("zstd: %s: unsupported format ", cur_name);
				fail("%s : Read error (39) : premature end ", cur_name);
			}
			magic |= (uint32_t)c << (8 * i);
		}
		if (magic == 0xfd2fb528) {
			frame();
		} else if ((magic & 0xfffffff0) == 0x184d2a50) {
			uint32_t n = 0;
			for (i = 0; i < 4; i++)
				n |= (uint32_t)byte() << (8 * i);
			while (n--)
				byte();
		} else if (first) {
			fail("zstd: %s: unsupported format ", cur_name);
		} else {
			fail("%s : Decoding error (36) : Unknown frame descriptor ", cur_name);
		}
		first = 0;
	}
}

static int has_suffix(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	return a > b && !strcmp(s + a - b, suf);
}

static void copy_meta(int fd, const struct stat *st)
{
	struct timespec ts[2];
	if (!getuid())
		fchown(fd, st->st_uid, st->st_gid);
	fchmod(fd, st->st_mode & 07777);
	ts[0].tv_sec = st->st_atime;
	ts[0].tv_nsec = st->st_atime_nsec;
	ts[1].tv_sec = st->st_mtime;
	ts[1].tv_nsec = st->st_mtime_nsec;
	utimensat(fd, NULL, ts, 0);
}

static void do_stdin(void)
{
	if (isatty(0)) {
		dprintf(2, "%s: stdin is a console, aborting\n", prog);
		status = 1;
		return;
	}
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s\n", fail_msg);
		status = 1;
		return;
	}
	cur_name = "stdin";
	in_fd = 0;
	out_fd = test ? -1 : 1;
	unzstd();
}

static void do_file(const char *name, const char *out_name)
{
	struct stat st;
	char *volatile out = NULL;
	volatile int in = -1, fd = -1, created = 0;
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s\n", fail_msg);
		status = 1;
		if (created)
			unlink(out);
		goto done;
	}
	cur_name = name;
	in = open(name, O_RDONLY | O_CLOEXEC);
	if (in < 0 || fstat(in, &st) < 0) {
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
		status = 1;
		goto done;
	}
	if (S_ISDIR(st.st_mode)) {
		warnx("%s is a directory -- ignored", name);
		goto done;
	}
	in_fd = in;
	if ((to_stdout && !out_name) || test) {
		out_fd = test ? -1 : 1;
		unzstd();
		if (test && !quiet)
			dprintf(2, "%-20s: %llu bytes \n", name, all_out);
		goto done;
	}
	if (out_name) {
		out = strdup(out_name);
	} else if (has_suffix(name, ".zst")) {
		out = strndup(name, strlen(name) - 4);
	} else if (has_suffix(name, ".tzst")) {
		out = malloc(strlen(name) + 1);
		sprintf(out, "%.*s.tar", (int)strlen(name) - 5, name);
	} else {
		dprintf(2, "%s: %s: unknown suffix (.zst/.tzst expected). Can't derive the output file name. "
			   "Specify it with -o dstFileName. Ignoring.\n", prog, name);
		status = 1;
		goto done;
	}
	if (force)
		unlink(out);
	fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		if (errno == EEXIST)
			dprintf(2, "%s: %s already exists; not overwritten  \n", prog, out);
		else
			dprintf(2, "%s: %s: %s\n", prog, out, strerror(errno));
		status = 1;
		goto done;
	}
	created = 1;
	out_fd = fd;
	unzstd();
	copy_meta(fd, &st);
	if (close(fd) < 0) {
		fd = -1;
		fail("zstd: %s: Write error: %s", out, strerror(errno));
	}
	fd = -1;
	created = 0;
	if (remove_src && unlink(name) < 0)
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
done:
	if (in >= 0)
		close(in);
	if (fd >= 0)
		close(fd);
	free(out);
}

static void usage(void)
{
	dprintf(2, "usage: %s -d [-cfqt] [--rm] [-o file] [file...]\n", prog);
	exit(1);
}

int main(int argc, char **argv)
{
	int i, nfiles = 0, opts = 1, decompress = 0, compress = 0;
	const char *b = strrchr(argv[0], '/'), *out_name = NULL;
	b = b ? b + 1 : argv[0];
	if (!strcmp(b, "unzstd"))
		decompress = 1;
	else if (!strcmp(b, "zstdcat"))
		decompress = to_stdout = force = 1;
	for (i = 1; i < argc; i++) {
		char *a = argv[i];
		if (!opts || a[0] != '-' || !a[1]) {
			argv[++nfiles] = a;
			continue;
		}
		if (!strcmp(a, "--")) {
			opts = 0;
			continue;
		}
		if (a[1] == '-') {
			a += 2;
			if (!strcmp(a, "decompress") || !strcmp(a, "uncompress"))
				decompress = 1;
			else if (!strcmp(a, "stdout"))
				to_stdout = force = 1;
			else if (!strcmp(a, "force"))
				force = 1;
			else if (!strcmp(a, "rm"))
				remove_src = 1;
			else if (!strcmp(a, "keep"))
				remove_src = 0;
			else if (!strcmp(a, "quiet"))
				quiet = 1;
			else if (!strcmp(a, "test"))
				test = 1;
			else if (!strcmp(a, "compress"))
				compress = 1;
			else if (!strncmp(a, "long", 4) || !strncmp(a, "memory", 6))
				long_window = 1;
			else if (strcmp(a, "verbose") &&
				 strcmp(a, "no-progress") && strncmp(a, "threads", 7)) {
				dprintf(2, "%s: unrecognized option '--%s'\n", prog, a);
				usage();
			}
			continue;
		}
		for (a++; *a; a++) {
			if (*a == 'd')
				decompress = 1;
			else if (*a == 'c')
				to_stdout = force = 1;
			else if (*a == 'f')
				force = 1;
			else if (*a == 'k')
				remove_src = 0;
			else if (*a == 'q')
				quiet = 1;
			else if (*a == 't')
				test = 1;
			else if (*a == 'z')
				compress = 1;
			else if (*a == 'o') {
				out_name = a[1] ? a + 1 : ++i < argc ? argv[i] : NULL;
				if (!out_name)
					usage();
				break;
			} else if (*a == 'T' || *a == 'M') {
				if (!a[1] && ++i >= argc)
					usage();
				break;
			} else if (*a != 'v' && !(*a >= '0' && *a <= '9')) {
				dprintf(2, "%s: invalid option -- '%c'\n", prog, *a);
				usage();
			}
		}
	}
	if (test)
		decompress = 1;
	if (compress || !decompress) {
		dprintf(2, "%s: only decompression is supported, use -d\n", prog);
		return 1;
	}
	if (out_name && nfiles > 1) {
		dprintf(2, "%s: -o cannot be used with several input files\n", prog);
		return 1;
	}
	if (!nfiles)
		do_stdin();
	for (i = 1; i <= nfiles; i++) {
		if (!strcmp(argv[i], "-"))
			do_stdin();
		else
			do_file(argv[i], out_name);
	}
	return status;
}
