#include <crc.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <sha256.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *prog = "xz";
static int to_stdout, force, keep, quiet, test, status;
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
	fail("%s: Compressed data is corrupt", cur_name);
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

static int in_fd, out_fd;
static unsigned char inbuf[1 << 16];
static unsigned char *ip, *iend;
static int in_eof;

static int reload(void)
{
	ssize_t n;
	if (in_eof)
		return 0;
	do
		n = read(in_fd, inbuf, sizeof inbuf);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		fail("%s: Read error: %s", cur_name, strerror(errno));
	if (!n)
		in_eof = 1;
	ip = inbuf;
	iend = inbuf + n;
	return n > 0;
}

static uint32_t in_crc;
static int crc_on;
static unsigned long long in_count;

static int getbyte(void)
{
	int c;
	if (ip == iend && !reload())
		return -1;
	c = *ip++;
	if (crc_on)
		in_crc = crc32(in_crc, ip - 1, 1);
	in_count++;
	return c;
}

static int byte(void)
{
	int c = getbyte();
	if (c < 0)
		fail("%s: Unexpected end of input", cur_name);
	return c;
}

static uint64_t varint(void)
{
	uint64_t v = 0;
	int i;
	for (i = 0; i < 9; i++) {
		int c = byte();
		v |= (uint64_t)(c & 0x7f) << (7 * i);
		if (!(c & 0x80)) {
			if (i && !c)
				corrupt();
			return v;
		}
	}
	corrupt();
	return 0;
}

static uint32_t le32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void write_all(const unsigned char *p, size_t n)
{
	while (n) {
		ssize_t w = write(out_fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			fail("%s: Write error: %s", out_fd == 1 ? "(stdout)" : cur_name, strerror(errno));
		}
		p += w;
		n -= w;
	}
}

static int check_type;
static uint32_t chk32;
static uint64_t chk64;
static struct sha256 chk256;
static unsigned long long block_out;

static void emit(const unsigned char *p, size_t n)
{
	if (!n)
		return;
	if (check_type == 1)
		chk32 = crc32(chk32, p, n);
	else if (check_type == 4)
		chk64 = crc64(chk64, p, n);
	else if (check_type == 10)
		sha256_update(&chk256, p, n);
	block_out += n;
	if (out_fd >= 0)
		write_all(p, n);
}

static int filter_id;
static unsigned delta_dist, delta_pos;
static unsigned char delta_hist[256];
static uint32_t bcj_pos, bcj_prev_pos, bcj_mask;
static unsigned char fbuf[(1 << 16) + 16];
static size_t fn;

static int ms_byte(unsigned b)
{
	return b == 0 || b == 0xff;
}

static size_t bcj_x86(unsigned char *buf, size_t size)
{
	static const unsigned char allowed[8] = { 1, 1, 1, 0, 1, 0, 0, 0 };
	static const unsigned char bitnum[8] = { 0, 1, 2, 2, 3, 3, 3, 3 };
	uint32_t prev_mask = bcj_mask, prev_pos = bcj_prev_pos, now = bcj_pos;
	size_t i = 0, limit;
	if (size < 5)
		return 0;
	if (now - prev_pos > 5)
		prev_pos = now - 5;
	limit = size - 5;
	while (i <= limit) {
		unsigned b = buf[i];
		uint32_t off;
		if (b != 0xe8 && b != 0xe9) {
			i++;
			continue;
		}
		off = now + (uint32_t)i - prev_pos;
		prev_pos = now + (uint32_t)i;
		if (off > 5) {
			prev_mask = 0;
		} else {
			uint32_t k;
			for (k = 0; k < off; k++) {
				prev_mask &= 0x77;
				prev_mask <<= 1;
			}
		}
		b = buf[i + 4];
		if (ms_byte(b) && allowed[(prev_mask >> 1) & 7] && (prev_mask >> 1) < 0x10) {
			uint32_t src = (uint32_t)b << 24 | buf[i + 3] << 16 | buf[i + 2] << 8 | buf[i + 1], dest;
			for (;;) {
				uint32_t n;
				dest = src - (now + (uint32_t)i + 5);
				if (!prev_mask)
					break;
				n = bitnum[prev_mask >> 1];
				b = (unsigned char)(dest >> (24 - n * 8));
				if (!ms_byte(b))
					break;
				src = dest ^ ((1u << (32 - n * 8)) - 1);
			}
			buf[i + 4] = (unsigned char)~(((dest >> 24) & 1) - 1);
			buf[i + 3] = dest >> 16;
			buf[i + 2] = dest >> 8;
			buf[i + 1] = dest;
			i += 5;
			prev_mask = 0;
		} else {
			i++;
			prev_mask |= 1;
			if (ms_byte(b))
				prev_mask |= 0x10;
		}
	}
	bcj_mask = prev_mask;
	bcj_prev_pos = prev_pos;
	bcj_pos = now + (uint32_t)i;
	return i;
}

static void filter_flush(int final)
{
	size_t done;
	if (filter_id == 3) {
		size_t i;
		for (i = 0; i < fn; i++) {
			fbuf[i] += delta_hist[(delta_dist + delta_pos) & 255];
			delta_hist[delta_pos-- & 255] = fbuf[i];
		}
		done = fn;
	} else {
		done = bcj_x86(fbuf, fn);
		if (final)
			done = fn;
	}
	emit(fbuf, done);
	memmove(fbuf, fbuf + done, fn - done);
	fn -= done;
}

static void out_data(const unsigned char *p, size_t n)
{
	if (!filter_id) {
		emit(p, n);
		return;
	}
	while (n) {
		size_t c = sizeof fbuf - fn;
		if (c > n)
			c = n;
		memcpy(fbuf + fn, p, c);
		fn += c;
		p += c;
		n -= c;
		if (fn == sizeof fbuf)
			filter_flush(0);
	}
}

static unsigned char *dict;
static size_t dsize, dpos, dfull, dflushed, dalloc;

static void dict_flush(void)
{
	if (dpos > dflushed)
		out_data(dict + dflushed, dpos - dflushed);
	if (dpos == dsize)
		dpos = 0;
	dflushed = dpos;
}

static void dict_put(unsigned c)
{
	dict[dpos++] = c;
	if (dfull < dsize)
		dfull++;
	if (dpos == dsize)
		dict_flush();
}

static void dict_copy(size_t dist, size_t len)
{
	size_t src = dpos > dist ? dpos - dist - 1 : dsize + dpos - dist - 1;
	while (len) {
		size_t n = len, k;
		unsigned char *d, *s;
		if (n > dsize - dpos)
			n = dsize - dpos;
		if (n > dsize - src)
			n = dsize - src;
		d = dict + dpos;
		s = dict + src;
		for (k = n; k; k--)
			*d++ = *s++;
		dpos += n;
		src += n;
		len -= n;
		if (src == dsize)
			src = 0;
		dfull = dfull + n > dsize ? dsize : dfull + n;
		if (dpos == dsize)
			dict_flush();
	}
}

static unsigned dict_get(size_t dist)
{
	return dict[dpos > dist ? dpos - dist - 1 : dsize + dpos - dist - 1];
}

static uint32_t rrange, rcode;
static size_t rc_left;

static inline int rc_byte(void)
{
	if (!rc_left--)
		corrupt();
	if (ip < iend) {
		in_count++;
		return *ip++;
	}
	return byte();
}

static void rc_init(void)
{
	int i;
	if (rc_byte())
		corrupt();
	rrange = 0xffffffff;
	rcode = 0;
	for (i = 0; i < 4; i++)
		rcode = rcode << 8 | rc_byte();
	if (rcode == 0xffffffff)
		corrupt();
}

static inline int bit(uint16_t *p)
{
	uint32_t bound;
	if (rrange < 1u << 24) {
		rrange <<= 8;
		rcode = rcode << 8 | rc_byte();
	}
	bound = (rrange >> 11) * *p;
	if (rcode < bound) {
		rrange = bound;
		*p += (2048 - *p) >> 5;
		return 0;
	}
	rrange -= bound;
	rcode -= bound;
	*p -= *p >> 5;
	return 1;
}

static uint32_t direct(int n)
{
	uint32_t r = 0;
	while (n--) {
		uint32_t t;
		if (rrange < 1u << 24) {
			rrange <<= 8;
			rcode = rcode << 8 | rc_byte();
		}
		rrange >>= 1;
		rcode -= rrange;
		t = 0 - (rcode >> 31);
		rcode += rrange & t;
		r = (r << 1) + (t + 1);
	}
	return r;
}

static unsigned tree(uint16_t *p, int bits)
{
	unsigned m = 1;
	int i;
	for (i = 0; i < bits; i++)
		m = m << 1 | bit(p + m);
	return m - (1u << bits);
}

static unsigned rtree(uint16_t *p, int bits)
{
	unsigned m = 1, r = 0;
	int i;
	for (i = 0; i < bits; i++) {
		unsigned b = bit(p + m);
		m = m << 1 | b;
		r |= b << i;
	}
	return r;
}

struct lenc {
	uint16_t choice, choice2, low[16][8], mid[16][8], high[256];
};

static struct {
	uint16_t is_match[12][16], is_rep[12], g0[12], g1[12], g2[12], rep0_long[12][16];
	uint16_t slot[4][64], spec[114], align[16];
	struct lenc len, rep_len;
	uint16_t lit[0x300 * 16];
} pr;
static int lc, lp, pb, st;
static uint32_t rep[4];
static int need_props, need_dict_reset;

static void reset_state(void)
{
	uint16_t *p = (uint16_t *)&pr;
	size_t i, n = sizeof pr / 2;
	for (i = 0; i < n; i++)
		p[i] = 1024;
	st = 0;
	rep[0] = rep[1] = rep[2] = rep[3] = 0;
}

static unsigned get_len(struct lenc *l, unsigned ps)
{
	if (!bit(&l->choice))
		return tree(l->low[ps], 3);
	if (!bit(&l->choice2))
		return 8 + tree(l->mid[ps], 3);
	return 16 + tree(l->high, 8);
}


static unsigned long long upos;

static void dict_reset(void)
{
	dict_flush();
	dfull = 0;
	upos = 0;
}

static void lzma_chunk(size_t unpacked)
{
	unsigned pmask = (1u << pb) - 1, lpmask = (1u << lp) - 1;
	while (unpacked) {
		unsigned ps = upos & pmask, len;
		if (!bit(&pr.is_match[st][ps])) {
			unsigned prev = dfull ? dict_get(0) : 0, sym = 1;
			uint16_t *p = pr.lit + 0x300 * ((((unsigned)upos & lpmask) << lc) + (prev >> (8 - lc)));
			if (st < 7) {
				while (sym < 0x100)
					sym = sym << 1 | bit(p + sym);
			} else {
				unsigned mb = dict_get(rep[0]), off = 0x100;
				while (sym < 0x100) {
					unsigned mbit, b;
					mb <<= 1;
					mbit = mb & off;
					b = bit(p + off + mbit + sym);
					sym = sym << 1 | b;
					off &= b ? mbit : ~mbit;
				}
			}
			dict_put(sym & 255);
			upos++;
			unpacked--;
			st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
			continue;
		}
		if (!bit(&pr.is_rep[st])) {
			unsigned slot;
			uint32_t d;
			len = get_len(&pr.len, ps);
			st = st < 7 ? 7 : 10;
			slot = tree(pr.slot[len < 4 ? len : 3], 6);
			if (slot < 4) {
				d = slot;
			} else {
				int nb = (slot >> 1) - 1;
				d = (2 | (slot & 1)) << nb;
				if (slot < 14) {
					d += rtree(pr.spec + d - slot - 1, nb);
				} else {
					d += direct(nb - 4) << 4;
					d += rtree(pr.align, 4);
				}
			}
			rep[3] = rep[2];
			rep[2] = rep[1];
			rep[1] = rep[0];
			rep[0] = d;
		} else {
			if (!bit(&pr.g0[st])) {
				if (!bit(&pr.rep0_long[st][ps])) {
					if (!dfull)
						corrupt();
					st = st < 7 ? 9 : 11;
					dict_put(dict_get(rep[0]));
					upos++;
					unpacked--;
					continue;
				}
			} else {
				uint32_t d;
				if (!bit(&pr.g1[st])) {
					d = rep[1];
				} else {
					if (!bit(&pr.g2[st])) {
						d = rep[2];
					} else {
						d = rep[3];
						rep[3] = rep[2];
					}
					rep[2] = rep[1];
				}
				rep[1] = rep[0];
				rep[0] = d;
			}
			len = get_len(&pr.rep_len, ps);
			st = st < 7 ? 8 : 11;
		}
		len += 2;
		if (rep[0] >= dfull || len > unpacked)
			corrupt();
		unpacked -= len;
		upos += len;
		dict_copy(rep[0], len);
	}
}

static void lzma2(void)
{
	need_props = need_dict_reset = 1;
	for (;;) {
		int c = byte();
		if (!c)
			break;
		if (c >= 0xe0 || c == 1) {
			need_props = 1;
			need_dict_reset = 0;
			dict_reset();
		} else if (need_dict_reset) {
			corrupt();
		}
		if (c >= 0x80) {
			size_t un = (size_t)(c & 0x1f) << 16, pk;
			un += byte() << 8;
			un += byte() + 1;
			pk = byte() << 8;
			pk += byte() + 1;
			if (c >= 0xc0) {
				int p = byte();
				if (p > 224)
					corrupt();
				lc = p % 9;
				p /= 9;
				lp = p % 5;
				pb = p / 5;
				if (lc + lp > 4)
					corrupt();
				need_props = 0;
				reset_state();
			} else if (need_props) {
				corrupt();
			} else if (c >= 0xa0) {
				reset_state();
			}
			rc_left = pk;
			rc_init();
			lzma_chunk(un);
			if (rrange < 1u << 24) {
				rrange <<= 8;
				rcode = rcode << 8 | rc_byte();
			}
			if (rc_left || rcode)
				corrupt();
		} else if (c <= 2) {
			size_t n = byte() << 8;
			n += byte() + 1;
			while (n--) {
				dict_put(byte());
				upos++;
			}
		} else {
			corrupt();
		}
	}
	dict_flush();
	if (filter_id)
		filter_flush(1);
}

struct rec {
	unsigned long long unpadded, size;
};
static struct rec *recs;
static size_t nrec, crec;

static uint64_t hvar(const unsigned char *h, size_t *q, size_t end)
{
	uint64_t v = 0;
	int i;
	for (i = 0; i < 9 && *q < end; i++) {
		int c = h[(*q)++];
		v |= (uint64_t)(c & 0x7f) << (7 * i);
		if (!(c & 0x80))
			return v;
	}
	corrupt();
	return 0;
}

static int check_size(int t)
{
	return t ? 4 << ((t - 1) / 3) : 0;
}

static void unsupported(void)
{
	fail("%s: Unsupported filter chain or filter options", cur_name);
}

static void block(int first)
{
	unsigned char h[1024], ck[64];
	size_t size = (first + 1) * 4, q = 2, i;
	unsigned long long comp_start, comp, want_comp = ~0ull, want_un = ~0ull;
	int flags, nf, f, dictb = -1, csize = check_size(check_type);
	h[0] = first;
	for (i = 1; i < size; i++)
		h[i] = byte();
	if (crc32(0, h, size - 4) != le32(h + size - 4))
		corrupt();
	flags = h[1];
	nf = (flags & 3) + 1;
	if (flags & 0x3c)
		unsupported();
	if (flags & 0x40)
		want_comp = hvar(h, &q, size - 4);
	if (flags & 0x80)
		want_un = hvar(h, &q, size - 4);
	filter_id = 0;
	for (f = 0; f < nf; f++) {
		uint64_t id = hvar(h, &q, size - 4), ps = hvar(h, &q, size - 4);
		if (q + ps > size - 4)
			corrupt();
		if (f == nf - 1) {
			if (id != 0x21 || ps != 1 || h[q] > 40)
				unsupported();
			dictb = h[q];
		} else if (nf > 2) {
			unsupported();
		} else if (id == 3 && ps == 1) {
			filter_id = 3;
			delta_dist = h[q] + 1;
			delta_pos = 0;
			memset(delta_hist, 0, sizeof delta_hist);
		} else if (id == 4 && (ps == 0 || ps == 4)) {
			filter_id = 4;
			bcj_pos = ps ? le32(h + q) : 0;
			bcj_prev_pos = (uint32_t)-5;
			bcj_mask = 0;
		} else {
			unsupported();
		}
		q += ps;
	}
	for (; q < size - 4; q++)
		if (h[q])
			unsupported();
	fn = 0;
	dsize = dictb == 40 ? 0xffffffffu : (size_t)(2 | (dictb & 1)) << (dictb / 2 + 11);
	if (want_un != ~0ull && want_un < dsize)
		dsize = want_un ? want_un : 1;
	if (dsize > dalloc) {
		free(dict);
		dict = malloc(dsize);
		if (!dict) {
			dalloc = 0;
			fail("%s: Memory allocation failed", cur_name);
		}
		dalloc = dsize;
	}
	dpos = dflushed = dfull = 0;
	upos = 0;
	block_out = 0;
	chk32 = 0;
	chk64 = 0;
	sha256_init(&chk256);
	comp_start = in_count;
	lzma2();
	comp = in_count - comp_start;
	if ((want_comp != ~0ull && want_comp != comp) || (want_un != ~0ull && want_un != block_out))
		corrupt();
	for (i = comp; i % 4; i++)
		if (byte())
			corrupt();
	for (i = 0; i < (size_t)csize; i++)
		ck[i] = byte();
	if (check_type == 1 && le32(ck) != chk32)
		corrupt();
	if (check_type == 4) {
		uint64_t v = 0;
		for (i = 0; i < 8; i++)
			v |= (uint64_t)ck[i] << (8 * i);
		if (v != chk64)
			corrupt();
	}
	if (check_type == 10) {
		unsigned char d[32];
		sha256_final(&chk256, d);
		if (memcmp(d, ck, 32))
			corrupt();
	}
	if (nrec == crec) {
		crec = crec ? crec * 2 : 64;
		recs = realloc(recs, crec * sizeof *recs);
		if (!recs)
			fail("%s: Memory allocation failed", cur_name);
	}
	recs[nrec].unpadded = size + comp + csize;
	recs[nrec++].size = block_out;
}

static void stream(int first_byte)
{
	static const unsigned char magic[6] = { 0xfd, '7', 'z', 'X', 'Z', 0 };
	unsigned char hdr[12], ftr[12];
	unsigned long long index_start;
	size_t i;
	int c;
	hdr[0] = first_byte;
	for (i = 1; i < 12; i++) {
		c = getbyte();
		if (c < 0) {
			if (memcmp(hdr, magic, i < 6 ? i : 6))
				fail("%s: File format not recognized", cur_name);
			fail("%s: Unexpected end of input", cur_name);
		}
		hdr[i] = c;
		if (i == 5 && memcmp(hdr, magic, 6))
			fail("%s: File format not recognized", cur_name);
	}
	if (crc32(0, hdr + 6, 2) != le32(hdr + 8))
		corrupt();
	if (hdr[6] || hdr[7] & 0xf0)
		fail("%s: Unsupported options", cur_name);
	check_type = hdr[7];
	if (check_type != 0 && check_type != 1 && check_type != 4 && check_type != 10)
		warnx("%s: Unsupported type of integrity check; not verifying file integrity", cur_name);
	nrec = 0;
	for (;;) {
		c = byte();
		if (!c)
			break;
		block(c);
	}
	index_start = in_count - 1;
	in_crc = crc32(0, "", 1);
	crc_on = 1;
	if (varint() != nrec)
		corrupt();
	for (i = 0; i < nrec; i++)
		if (varint() != recs[i].unpadded || varint() != recs[i].size)
			corrupt();
	while ((in_count - index_start) % 4)
		if (byte())
			corrupt();
	crc_on = 0;
	{
		uint32_t want = in_crc;
		unsigned char b[4];
		unsigned long long isize;
		for (i = 0; i < 4; i++)
			b[i] = byte();
		if (le32(b) != want)
			corrupt();
		isize = in_count - index_start;
		for (i = 0; i < 12; i++)
			ftr[i] = byte();
		if (crc32(0, ftr + 4, 6) != le32(ftr) || ftr[10] != 'Y' || ftr[11] != 'Z' ||
		    memcmp(ftr + 8, hdr + 6, 2) || ((unsigned long long)le32(ftr + 4) + 1) * 4 != isize)
			corrupt();
	}
}

static void unxz(void)
{
	int c, n = 0;
	ip = iend = inbuf;
	in_eof = 0;
	in_count = 0;
	crc_on = 0;
	c = getbyte();
	if (c < 0)
		fail("%s: File format not recognized", cur_name);
	stream(c);
	for (;;) {
		c = getbyte();
		if (c < 0) {
			if (n % 4)
				corrupt();
			return;
		}
		if (!c) {
			n++;
			continue;
		}
		if (n % 4)
			corrupt();
		n = 0;
		stream(c);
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
		dprintf(2, "%s: Compressed data cannot be read from a terminal\n", prog);
		status = 1;
		return;
	}
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s: %s\n", prog, fail_msg);
		status = 1;
		return;
	}
	cur_name = "(stdin)";
	in_fd = 0;
	out_fd = test ? -1 : 1;
	unxz();
}

static void do_file(const char *name)
{
	struct stat st;
	char *volatile out = NULL;
	volatile int in = -1, fd = -1, created = 0;
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s: %s\n", prog, fail_msg);
		status = 1;
		if (created)
			unlink(out);
		goto done;
	}
	cur_name = name;
	if (lstat(name, &st) < 0) {
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
		status = 1;
		goto done;
	}
	if (S_ISLNK(st.st_mode) && !force && !to_stdout && !test) {
		warnx("%s: Is a symbolic link, skipping", name);
		goto done;
	}
	in = open(name, O_RDONLY | O_CLOEXEC);
	if (in < 0 || fstat(in, &st) < 0) {
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
		status = 1;
		goto done;
	}
	if (S_ISDIR(st.st_mode)) {
		warnx("%s: Is a directory, skipping", name);
		goto done;
	}
	if (!S_ISREG(st.st_mode) && !to_stdout && !test) {
		warnx("%s: Not a regular file, skipping", name);
		goto done;
	}
	in_fd = in;
	if (to_stdout || test) {
		out_fd = test ? -1 : 1;
		unxz();
		goto done;
	}
	if (has_suffix(name, ".xz")) {
		out = strndup(name, strlen(name) - 3);
	} else if (has_suffix(name, ".txz")) {
		out = malloc(strlen(name) + 1);
		sprintf(out, "%.*s.tar", (int)strlen(name) - 4, name);
	} else {
		static const unsigned char magic[6] = { 0xfd, '7', 'z', 'X', 'Z', 0 };
		unsigned char m[6];
		if (read(in, m, 6) != 6 || memcmp(m, magic, 6))
			fail("%s: File format not recognized", name);
		warnx("%s: Filename has an unknown suffix, skipping", name);
		goto done;
	}
	if (st.st_nlink > 1 && !force) {
		warnx("%s: Input file has more than one hard link, skipping", name);
		goto done;
	}
	if (force)
		unlink(out);
	fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		dprintf(2, "%s: %s: %s\n", prog, out, strerror(errno));
		status = 1;
		goto done;
	}
	created = 1;
	out_fd = fd;
	unxz();
	copy_meta(fd, &st);
	if (close(fd) < 0) {
		fd = -1;
		fail("%s: Write error: %s", out, strerror(errno));
	}
	fd = -1;
	created = 0;
	if (!keep && unlink(name) < 0)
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
	dprintf(2, "usage: %s -d [-cfkqt] [file...]\n", prog);
	exit(1);
}

int main(int argc, char **argv)
{
	int i, nfiles = 0, opts = 1, decompress = 0, compress = 0;
	const char *b = strrchr(argv[0], '/');
	b = b ? b + 1 : argv[0];
	prog = b;
	if (!strcmp(b, "unxz"))
		decompress = 1;
	else if (!strcmp(b, "xzcat"))
		decompress = to_stdout = 1;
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
			else if (!strcmp(a, "stdout") || !strcmp(a, "to-stdout"))
				to_stdout = 1;
			else if (!strcmp(a, "force"))
				force = 1;
			else if (!strcmp(a, "keep"))
				keep = 1;
			else if (!strcmp(a, "quiet"))
				quiet = 1;
			else if (!strcmp(a, "test"))
				test = 1;
			else if (!strcmp(a, "compress"))
				compress = 1;
			else if (strncmp(a, "threads=", 8) && strncmp(a, "memlimit", 8) && strcmp(a, "verbose") &&
				 strcmp(a, "single-stream")) {
				dprintf(2, "%s: unrecognized option '--%s'\n", prog, a);
				usage();
			}
			continue;
		}
		for (a++; *a; a++) {
			if (*a == 'd')
				decompress = 1;
			else if (*a == 'c')
				to_stdout = 1;
			else if (*a == 'f')
				force = 1;
			else if (*a == 'k')
				keep = 1;
			else if (*a == 'q')
				quiet = 1;
			else if (*a == 't')
				test = 1;
			else if (*a == 'z')
				compress = 1;
			else if (*a == 'T' || *a == 'M') {
				if (!a[1] && ++i >= argc)
					usage();
				break;
			} else if (*a != 'v' && *a != 'e' && !(*a >= '0' && *a <= '9')) {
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
	if (!nfiles)
		do_stdin();
	for (i = 1; i <= nfiles; i++) {
		if (!strcmp(argv[i], "-"))
			do_stdin();
		else
			do_file(argv[i]);
	}
	return status;
}
