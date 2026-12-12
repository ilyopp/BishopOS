#include <crc.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

static const unsigned short len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
					    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const unsigned char len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
					     2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const unsigned short dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
					     257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289,
					     16385, 24577 };
static const unsigned char dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
					      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const unsigned char cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static const char *prog = "gzip";
static int to_stdout, decompress, force, keep, quiet, test, members, verbose, no_name, level = 6, status;
static jmp_buf fail_jmp;
static char fail_msg[512];
static int fail_nl;

static void fail(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(fail_msg, sizeof fail_msg, fmt, ap);
	va_end(ap);
	fail_nl = strstr(fmt, "%s: ") == fmt && (strstr(fmt, "compressed data") || strstr(fmt, "end of file") ||
						 strstr(fmt, "gzip format"));
	longjmp(fail_jmp, 1);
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

static const char *cur_name;
static int in_fd, out_fd;
static unsigned long long total_in, total_out;

#define KEEP 16
#define ISZ 65536
static unsigned char inbuf[KEEP + ISZ];
static unsigned char *ip = inbuf + KEEP, *iend = inbuf + KEEP;

static void in_reset(int fd)
{
	in_fd = fd;
	memset(inbuf, 0, KEEP);
	ip = iend = inbuf + KEEP;
	total_in = 0;
}

static int reload(void)
{
	ssize_t n;
	memmove(inbuf, iend - KEEP, KEEP);
	do
		n = read(in_fd, inbuf + KEEP, ISZ);
	while (n < 0 && errno == EINTR);
	if (n < 0)
		fail("%s: %s", cur_name, strerror(errno));
	ip = inbuf + KEEP;
	iend = ip + n;
	total_in += n;
	return n > 0;
}

static int getbyte(void)
{
	if (ip == iend && !reload())
		return -1;
	return *ip++;
}

static void write_all(int fd, const unsigned char *p, size_t n)
{
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			fail("%s: %s", fd == 1 ? "stdout" : cur_name, strerror(errno));
		}
		p += w;
		n -= w;
	}
}

#define OSZ (1 << 18)
static unsigned char obuf[OSZ + 512];
static size_t op, ofl;
static uint32_t ocrc;

static void out_flush(void)
{
	if (op > ofl) {
		ocrc = crc32(ocrc, obuf + ofl, op - ofl);
		if (out_fd >= 0)
			write_all(out_fd, obuf + ofl, op - ofl);
		total_out += op - ofl;
		ofl = op;
	}
}

static void out_slide(void)
{
	out_flush();
	memmove(obuf, obuf + op - 32768, 32768);
	op = ofl = 32768;
}

static uint64_t bb;
static int bn, over;

typedef uint64_t __attribute__((may_alias, aligned(1))) u64_any;

static uint64_t load64(const unsigned char *p)
{
	return *(const u64_any *)p;
}

static void need(int n)
{
	if (bn >= n)
		return;
	bb &= ((uint64_t)1 << bn) - 1;
	if (iend - ip >= 8) {
		bb |= load64(ip) << bn;
		ip += (63 - bn) >> 3;
		bn |= 56;
		return;
	}
	while (bn < n) {
		int c;
		if (ip < iend)
			c = *ip++;
		else if ((c = getbyte()) < 0) {
			c = 0;
			if (++over > 32)
				fail("%s: unexpected end of file", cur_name);
		}
		bb |= (uint64_t)c << bn;
		bn += 8;
	}
}

static unsigned getbits(int n)
{
	unsigned v;
	if (!n)
		return 0;
	need(n);
	v = bb & ((1u << n) - 1);
	bb >>= n;
	bn -= n;
	return v;
}

#define FB 10
struct huff {
	unsigned short count[16], sym[320], fast[1 << FB];
	int lone;
};

static unsigned rev(unsigned code, int len)
{
	unsigned r = 0;
	while (len--) {
		r = r << 1 | (code & 1);
		code >>= 1;
	}
	return r;
}

static int build(struct huff *h, const unsigned char *len, int n)
{
	int off[16], left = 1, i, l, k = 0;
	unsigned code = 0;
	memset(h->count, 0, sizeof h->count);
	for (i = 0; i < n; i++)
		h->count[len[i]]++;
	h->lone = n - h->count[0] == 1 && h->count[1] == 1;
	h->count[0] = 0;
	for (l = 1; l < 16; l++) {
		left = left * 2 - h->count[l];
		if (left < 0)
			return -1;
	}
	off[1] = 0;
	for (l = 1; l < 15; l++)
		off[l + 1] = off[l] + h->count[l];
	for (i = 0; i < n; i++)
		if (len[i])
			h->sym[off[len[i]]++] = i;
	memset(h->fast, 0, sizeof h->fast);
	for (l = 1; l < 16; l++) {
		for (i = 0; i < h->count[l]; i++, k++, code++)
			if (l <= FB) {
				unsigned r;
				for (r = rev(code, l); r < 1u << FB; r += 1u << l)
					h->fast[r] = h->sym[k] << 4 | l;
			}
		code <<= 1;
	}
	return left;
}

static int decode(const struct huff *h)
{
	unsigned e;
	int code = 0, first = 0, index = 0, l;
	need(15);
	e = h->fast[bb & ((1u << FB) - 1)];
	if (e) {
		bb >>= e & 15;
		bn -= e & 15;
		return e >> 4;
	}
	for (l = 1; l < 16; l++) {
		int count = h->count[l];
		code |= (bb >> (l - 1)) & 1;
		if (code - count < first) {
			bb >>= l;
			bn -= l;
			return h->sym[index + (code - first)];
		}
		index += count;
		first = (first + count) << 1;
		code <<= 1;
	}
	fail("%s: invalid compressed data--format violated", cur_name);
	return -1;
}

static void bad_data(void)
{
	fail("%s: invalid compressed data--format violated", cur_name);
}

static void codes(const struct huff *lit, const struct huff *dist)
{
	for (;;) {
		int sym = decode(lit);
		if (op >= OSZ)
			out_slide();
		if (sym < 256) {
			obuf[op++] = sym;
		} else if (sym == 256) {
			return;
		} else {
			unsigned len, d;
			unsigned char *s, *t;
			sym -= 257;
			if (sym >= 29)
				bad_data();
			len = len_base[sym] + getbits(len_extra[sym]);
			sym = decode(dist);
			if (sym >= 30)
				bad_data();
			d = dist_base[sym] + getbits(dist_extra[sym]);
			if (d > op)
				bad_data();
			s = obuf + op - d;
			t = obuf + op;
			op += len;
			while (len--)
				*t++ = *s++;
		}
	}
}

static struct huff fixed_lit, fixed_dist;
static int fixed_ready;

static void inflate_stream(void)
{
	int last;
	do {
		int type;
		last = getbits(1);
		type = getbits(2);
		if (type == 0) {
			unsigned len, nlen;
			getbits(bn & 7);
			len = getbits(16);
			nlen = getbits(16);
			if (len != (~nlen & 0xffff))
				bad_data();
			while (len && bn) {
				if (op >= OSZ)
					out_slide();
				obuf[op++] = getbits(8);
				len--;
			}
			while (len) {
				size_t chunk;
				if (ip == iend && !reload())
					fail("%s: unexpected end of file", cur_name);
				if (op >= OSZ)
					out_slide();
				chunk = iend - ip;
				if (chunk > len)
					chunk = len;
				if (chunk > OSZ + 256 - op)
					chunk = OSZ + 256 - op;
				memcpy(obuf + op, ip, chunk);
				op += chunk;
				ip += chunk;
				len -= chunk;
			}
		} else if (type == 1) {
			if (!fixed_ready) {
				unsigned char l[288];
				int i;
				for (i = 0; i < 288; i++)
					l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
				build(&fixed_lit, l, 288);
				memset(l, 5, 30);
				build(&fixed_dist, l, 30);
				fixed_ready = 1;
			}
			codes(&fixed_lit, &fixed_dist);
		} else if (type == 2) {
			static struct huff lit, dist, cl;
			unsigned char lens[320];
			int nlen = getbits(5) + 257, ndist = getbits(5) + 1, ncode = getbits(4) + 4, i, err;
			if (nlen > 286 || ndist > 30)
				bad_data();
			memset(lens, 0, 19);
			for (i = 0; i < ncode; i++)
				lens[cl_order[i]] = getbits(3);
			if (build(&cl, lens, 19))
				bad_data();
			for (i = 0; i < nlen + ndist;) {
				int sym = decode(&cl), rep, val = 0;
				if (sym < 16) {
					lens[i++] = sym;
					continue;
				}
				if (sym == 16) {
					if (!i)
						bad_data();
					val = lens[i - 1];
					rep = 3 + getbits(2);
				} else if (sym == 17) {
					rep = 3 + getbits(3);
				} else {
					rep = 11 + getbits(7);
				}
				if (i + rep > nlen + ndist)
					bad_data();
				while (rep--)
					lens[i++] = val;
			}
			if (!lens[256])
				bad_data();
			err = build(&lit, lens, nlen);
			if (err < 0 || (err > 0 && !lit.lone))
				bad_data();
			err = build(&dist, lens + nlen, ndist);
			if (err < 0 || (err > 0 && !dist.lone))
				bad_data();
			codes(&lit, &dist);
		} else {
			bad_data();
		}
	} while (!last);
}

static int need_byte(void)
{
	int c = getbyte();
	if (c < 0)
		fail("%s: unexpected end of file", cur_name);
	return c;
}

static void gunzip_stream(void)
{
	int member = 0;
	for (;;) {
		int c = getbyte(), flg, i;
		uint32_t want_crc, want_len;
		if (c < 0) {
			if (!member)
				fail("%s: unexpected end of file", cur_name);
			return;
		}
		if (c != 0x1f || (c = getbyte()) != 0x8b) {
			if (!member)
				fail("%s: not in gzip format", cur_name);
			if (!quiet)
				dprintf(2, "\n");
			warnx("%s: decompression OK, trailing garbage ignored", cur_name);
			return;
		}
		if ((c = need_byte()) != 8)
			fail("%s: unknown method %d -- not supported", cur_name, c);
		flg = need_byte();
		if (flg & 0xe0)
			fail("%s: has flags 0x%x -- not supported", cur_name, flg);
		for (i = 0; i < 6; i++)
			need_byte();
		if (flg & 4) {
			int xlen = need_byte();
			xlen |= need_byte() << 8;
			while (xlen--)
				need_byte();
		}
		if (flg & 8)
			while (need_byte())
				;
		if (flg & 16)
			while (need_byte())
				;
		if (flg & 2) {
			need_byte();
			need_byte();
		}
		out_flush();
		op = ofl = 0;
		ocrc = 0;
		total_out = 0;
		bb = 0;
		bn = over = 0;
		inflate_stream();
		if (bn / 8 < over)
			fail("%s: unexpected end of file", cur_name);
		ip -= bn / 8 - over;
		bb = 0;
		bn = over = 0;
		out_flush();
		want_crc = 0;
		for (i = 0; i < 4; i++)
			want_crc |= (uint32_t)need_byte() << (8 * i);
		want_len = 0;
		for (i = 0; i < 4; i++)
			want_len |= (uint32_t)need_byte() << (8 * i);
		if (want_crc != ocrc)
			fail("%s: invalid compressed data--crc error", cur_name);
		if (want_len != (uint32_t)total_out)
			fail("%s: invalid compressed data--length error", cur_name);
		if (members)
			printf("%llu\n", total_in - (unsigned long long)(iend - ip));
		member++;
	}
}

#define WSIZE 32768
#define WMASK (WSIZE - 1)
#define DBUF (1 << 20)
#define LOOK 262
#define HBITS 15
#define NSYM 16384

static unsigned char *win;
static int32_t head[1 << HBITS], prv[WSIZE];
static long wend, pos, bstart, blen, mstart;
static int ineof;
static uint32_t icrc;
static unsigned short sl[NSYM], sd[NSYM];
static int nsym;
static unsigned lfreq[286], dfreq[30];
static int good_len, max_lazy, nice_len, max_chain;
static unsigned char len_code[259], len_ready, dcode_lo[256], dcode_hi[256];

static unsigned char wbuf[1 << 16];
static size_t wn;
static uint64_t wb;
static int wbits;

static void wflush(void)
{
	if (wn) {
		write_all(out_fd, wbuf, wn);
		total_out += wn;
		wn = 0;
	}
}

static void wbyte(int c)
{
	if (wn == sizeof wbuf)
		wflush();
	wbuf[wn++] = c;
}

static void putbits(unsigned v, int n)
{
	wb |= (uint64_t)v << wbits;
	wbits += n;
	while (wbits >= 8) {
		wbyte(wb & 255);
		wb >>= 8;
		wbits -= 8;
	}
}

static void walign(void)
{
	if (wbits)
		putbits(0, 8 - wbits);
}

static void tables(void)
{
	int c, l, d;
	for (c = 0; c < 29; c++)
		for (l = len_base[c]; l < len_base[c] + (1 << len_extra[c]) && l <= 258; l++)
			len_code[l] = c;
	len_code[258] = 28;
	len_ready = 1;
	for (c = 0; c < 30; c++)
		for (d = dist_base[c]; d < dist_base[c] + (1 << dist_extra[c]); d++) {
			if (d - 1 < 256)
				dcode_lo[d - 1] = c;
			else
				dcode_hi[(d - 1) >> 7] = c;
		}
}

static int dcode(unsigned d)
{
	return d - 1 < 256 ? dcode_lo[d - 1] : dcode_hi[(d - 1) >> 7];
}

static const unsigned *sort_freq;

static int by_freq(const void *a, const void *b)
{
	unsigned x = sort_freq[*(const int *)a], y = sort_freq[*(const int *)b];
	if (x != y)
		return x < y ? -1 : 1;
	return *(const int *)a - *(const int *)b;
}

static void huff_lengths(const unsigned *freq, int n, int limit, unsigned char *len)
{
	int idx[320], par[640], dep[640], bl[16] = { 0 }, m = 0, i, l, nl = 0, ni, nn;
	unsigned long w[640], total = 0;
	memset(len, 0, n);
	for (i = 0; i < n; i++)
		if (freq[i])
			idx[m++] = i;
	if (m == 1) {
		len[idx[0]] = 1;
		return;
	}
	if (!m)
		return;
	sort_freq = freq;
	qsort(idx, m, sizeof *idx, by_freq);
	for (i = 0; i < m; i++)
		w[i] = freq[idx[i]];
	ni = nn = m;
	while (nn < 2 * m - 1) {
		int k, ch[2];
		for (k = 0; k < 2; k++)
			ch[k] = nl < m && (ni >= nn || w[nl] <= w[ni]) ? nl++ : ni++;
		w[nn] = w[ch[0]] + w[ch[1]];
		par[ch[0]] = par[ch[1]] = nn;
		nn++;
	}
	dep[2 * m - 2] = 0;
	for (i = 2 * m - 3; i >= 0; i--)
		dep[i] = dep[par[i]] + 1;
	for (i = 0; i < m; i++)
		bl[dep[i] > limit ? limit : dep[i]]++;
	for (l = 1; l <= limit; l++)
		total += (unsigned long)bl[l] << (limit - l);
	while (total > 1ul << limit) {
		bl[limit]--;
		for (l = limit - 1; l > 0; l--)
			if (bl[l]) {
				bl[l]--;
				bl[l + 1] += 2;
				break;
			}
		total--;
	}
	i = 0;
	for (l = limit; l > 0; l--)
		while (bl[l]--)
			len[idx[i++]] = l;
}

static void gen_codes(const unsigned char *len, int n, unsigned short *code)
{
	unsigned short count[16] = { 0 }, next[16];
	unsigned c = 0;
	int i, l;
	for (i = 0; i < n; i++)
		count[len[i]]++;
	count[0] = 0;
	for (l = 1; l < 16; l++) {
		c = (c + count[l - 1]) << 1;
		next[l] = c;
	}
	for (i = 0; i < n; i++)
		if (len[i])
			code[i] = rev(next[len[i]]++, len[i]);
}

static void write_syms(const unsigned short *lc, const unsigned char *ll, const unsigned short *dc,
		       const unsigned char *dl)
{
	int i;
	for (i = 0; i < nsym; i++) {
		if (!sd[i]) {
			putbits(lc[sl[i]], ll[sl[i]]);
		} else {
			int c = len_code[sl[i]], d = dcode(sd[i]);
			putbits(lc[257 + c], ll[257 + c]);
			if (len_extra[c])
				putbits(sl[i] - len_base[c], len_extra[c]);
			putbits(dc[d], dl[d]);
			if (dist_extra[d])
				putbits(sd[i] - dist_base[d], dist_extra[d]);
		}
	}
	putbits(lc[256], ll[256]);
}

static void emit_block(int last)
{
	unsigned char ll[286], dl[30], cll[19], rs[320], rx[320], all[316], fl[288], fdl[30];
	unsigned short lc[286], dc[30], cc[19], flc[288], fdc[30];
	unsigned cf[19] = { 0 }, lf[286], df[30];
	unsigned long dyn, fix, sto, extra = 0;
	int nlit, ndist, nr = 0, i, hclen;
	memcpy(lf, lfreq, sizeof lf);
	memcpy(df, dfreq, sizeof df);
	lf[256] = 1;
	if (!lf[0])
		lf[0] = 1;
	for (i = 0; i < 2; i++)
		if (!df[i])
			df[i] = 1;
	huff_lengths(lf, 286, 15, ll);
	huff_lengths(df, 30, 15, dl);
	for (nlit = 286; nlit > 257 && !ll[nlit - 1]; nlit--)
		;
	for (ndist = 30; ndist > 1 && !dl[ndist - 1]; ndist--)
		;
	memcpy(all, ll, nlit);
	memcpy(all + nlit, dl, ndist);
	for (i = 0; i < nlit + ndist;) {
		int v = all[i], run = 1;
		while (i + run < nlit + ndist && all[i + run] == v)
			run++;
		if (!v && run >= 3) {
			if (run > 138)
				run = 138;
			rs[nr] = run >= 11 ? 18 : 17;
			rx[nr++] = run >= 11 ? run - 11 : run - 3;
			i += run;
		} else if (v && run >= 4) {
			rs[nr] = v;
			rx[nr++] = 0;
			run--;
			if (run > 6)
				run = 6;
			rs[nr] = 16;
			rx[nr++] = run - 3;
			i += run + 1;
		} else {
			rs[nr] = v;
			rx[nr++] = 0;
			i++;
		}
	}
	for (i = 0; i < nr; i++)
		cf[rs[i]]++;
	huff_lengths(cf, 19, 7, cll);
	for (hclen = 19; hclen > 4 && !cll[cl_order[hclen - 1]]; hclen--)
		;
	for (i = 0; i < nsym; i++)
		if (sd[i]) {
			int c = len_code[sl[i]];
			extra += len_extra[c] + dist_extra[dcode(sd[i])];
		}
	dyn = 3 + 14 + 3 * hclen;
	for (i = 0; i < nr; i++)
		dyn += cll[rs[i]] + (rs[i] == 16 ? 2 : rs[i] == 17 ? 3 : rs[i] == 18 ? 7 : 0);
	for (i = 0; i < 286; i++)
		if (lfreq[i] || i == 256)
			dyn += (unsigned long)(i == 256 ? 1 : lfreq[i]) * ll[i];
	for (i = 0; i < 30; i++)
		dyn += (unsigned long)dfreq[i] * dl[i];
	dyn += extra;
	for (i = 0; i < 288; i++)
		fl[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
	memset(fdl, 5, 30);
	fix = 3 + 7 + extra;
	for (i = 0; i < 286; i++)
		fix += (unsigned long)lfreq[i] * fl[i];
	for (i = 0; i < 30; i++)
		fix += (unsigned long)dfreq[i] * 5;
	sto = 0;
	{
		long left = blen;
		do {
			long c = left > 65535 ? 65535 : left;
			sto += 3 + 7 + 32 + 8 * c;
			left -= c;
		} while (left > 0);
	}
	if (sto <= dyn && sto <= fix) {
		long left = blen, at = bstart;
		do {
			long c = left > 65535 ? 65535 : left, k;
			putbits(last && c == left, 1);
			putbits(0, 2);
			walign();
			putbits(c, 16);
			putbits(~c & 0xffff, 16);
			for (k = 0; k < c; k++)
				wbyte(win[at + k]);
			at += c;
			left -= c;
		} while (left > 0);
	} else if (fix <= dyn) {
		putbits(last, 1);
		putbits(1, 2);
		gen_codes(fl, 288, flc);
		gen_codes(fdl, 30, fdc);
		write_syms(flc, fl, fdc, fdl);
	} else {
		putbits(last, 1);
		putbits(2, 2);
		gen_codes(ll, 286, lc);
		gen_codes(dl, 30, dc);
		gen_codes(cll, 19, cc);
		putbits(nlit - 257, 5);
		putbits(ndist - 1, 5);
		putbits(hclen - 4, 4);
		for (i = 0; i < hclen; i++)
			putbits(cll[cl_order[i]], 3);
		for (i = 0; i < nr; i++) {
			putbits(cc[rs[i]], cll[rs[i]]);
			if (rs[i] == 16)
				putbits(rx[i], 2);
			else if (rs[i] == 17)
				putbits(rx[i], 3);
			else if (rs[i] == 18)
				putbits(rx[i], 7);
		}
		write_syms(lc, ll, dc, dl);
	}
	bstart += blen;
	blen = 0;
	nsym = 0;
	memset(lfreq, 0, sizeof lfreq);
	memset(dfreq, 0, sizeof dfreq);
}

static void emit_lit(int c)
{
	sl[nsym] = c;
	sd[nsym++] = 0;
	lfreq[c]++;
	blen++;
	if (nsym == NSYM)
		emit_block(0);
}

static void emit_match(int len, int dist)
{
	sl[nsym] = len;
	sd[nsym++] = dist;
	lfreq[257 + len_code[len]]++;
	dfreq[dcode(dist)]++;
	blen += len;
	if (nsym == NSYM)
		emit_block(0);
}

static void fill(void)
{
	if (ineof || wend - pos >= LOOK)
		return;
	if (wend == WSIZE + DBUF) {
		long shift = pos - WSIZE, i;
		if (bstart < shift)
			emit_block(0);
		memmove(win, win + shift, wend - shift);
		wend -= shift;
		pos -= shift;
		bstart -= shift;
		mstart -= shift;
		for (i = 0; i < 1 << HBITS; i++)
			head[i] = head[i] >= shift ? head[i] - shift : -1;
		for (i = 0; i < WSIZE; i++)
			prv[i] = prv[i] >= shift ? prv[i] - shift : -1;
	}
	while (wend < WSIZE + DBUF) {
		ssize_t n = read(in_fd, win + wend, WSIZE + DBUF - wend);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			fail("%s: %s", cur_name, strerror(errno));
		}
		if (!n) {
			ineof = 1;
			break;
		}
		icrc = crc32(icrc, win + wend, n);
		total_in += n;
		wend += n;
	}
}

static long insert(long p)
{
	unsigned h;
	long old;
	if (p + 2 >= wend)
		return -1;
	h = ((uint32_t)(win[p] | win[p + 1] << 8 | win[p + 2] << 16) * 2654435761u) >> (32 - HBITS);
	old = head[h];
	prv[p & WMASK] = old;
	head[h] = p;
	return old;
}

static int longest(long cur, long cand, int best)
{
	int chain = max_chain, maxlen = wend - cur > 258 ? 258 : wend - cur;
	long limit = cur - WSIZE;
	const unsigned char *s = win + cur;
	if (best >= maxlen)
		return maxlen;
	if (best >= good_len)
		chain >>= 2;
	while (cand >= 0 && cand >= limit && chain-- > 0) {
		const unsigned char *m = win + cand;
		long next;
		if (m[best] == s[best] && m[0] == s[0] && m[1] == s[1]) {
			int l = 2;
			while (l + 8 <= maxlen) {
				uint64_t x = load64(m + l) ^ load64(s + l);
				if (x) {
					while (!(x & 255)) {
						x >>= 8;
						l++;
					}
					break;
				}
				l += 8;
			}
			if (l + 8 > maxlen)
				while (l < maxlen && m[l] == s[l])
					l++;
			if (l > best) {
				best = l;
				mstart = cand;
				if (l >= nice_len || l >= maxlen)
					break;
			}
		}
		next = prv[cand & WMASK];
		if (next >= cand)
			break;
		cand = next;
	}
	return best;
}

static void deflate_fast(void)
{
	for (;;) {
		long look, hh;
		int len = 2;
		fill();
		look = wend - pos;
		if (look <= 0)
			break;
		hh = insert(pos);
		if (hh >= 0 && pos - hh <= WSIZE)
			len = longest(pos, hh, 2);
		if (len >= 3) {
			emit_match(len, pos - mstart);
			if (len <= max_lazy) {
				long q;
				for (q = pos + 1; q < pos + len; q++)
					insert(q);
			}
			pos += len;
		} else {
			emit_lit(win[pos]);
			pos++;
		}
	}
}

static void deflate_lazy(void)
{
	int match_len = 2, prev_len, avail = 0;
	long pmatch;
	for (;;) {
		long look, hh;
		fill();
		look = wend - pos;
		if (look <= 0)
			break;
		hh = insert(pos);
		prev_len = match_len;
		pmatch = mstart;
		match_len = 2;
		if (hh >= 0 && prev_len < max_lazy && pos - hh <= WSIZE) {
			match_len = longest(pos, hh, prev_len);
			if (match_len == 3 && pos - mstart > 4096)
				match_len = 2;
		}
		if (prev_len >= 3 && match_len <= prev_len) {
			long endp = pos - 1 + prev_len, q;
			emit_match(prev_len, pos - 1 - pmatch);
			for (q = pos + 1; q < endp; q++)
				insert(q);
			pos = endp;
			avail = 0;
			match_len = 2;
		} else if (avail) {
			emit_lit(win[pos - 1]);
			pos++;
		} else {
			avail = 1;
			pos++;
		}
	}
	if (avail)
		emit_lit(win[pos - 1]);
}

static const struct {
	unsigned short good, lazy, nice, chain;
} levels[10] = { { 0, 0, 0, 0 },	   { 4, 4, 8, 4 },	   { 4, 5, 16, 8 },	{ 4, 6, 32, 32 },
		 { 4, 4, 16, 16 },	   { 8, 16, 32, 32 },	   { 8, 16, 128, 128 }, { 8, 32, 128, 256 },
		 { 32, 128, 258, 1024 }, { 32, 258, 258, 4096 } };

static void gzip_stream(const char *stored_name, long mtime)
{
	int i;
	if (!win && !(win = malloc(WSIZE + DBUF + 8)))
		fail("out of memory");
	if (!len_ready)
		tables();
	memset(head, 0xff, sizeof head);
	memset(prv, 0xff, sizeof prv);
	wend = pos = bstart = blen = mstart = 0;
	nsym = 0;
	ineof = 0;
	icrc = 0;
	memset(lfreq, 0, sizeof lfreq);
	memset(dfreq, 0, sizeof dfreq);
	wn = 0;
	wb = 0;
	wbits = 0;
	total_out = 0;
	good_len = levels[level].good;
	max_lazy = levels[level].lazy;
	nice_len = levels[level].nice;
	max_chain = levels[level].chain;
	wbyte(0x1f);
	wbyte(0x8b);
	wbyte(8);
	wbyte(stored_name ? 8 : 0);
	for (i = 0; i < 4; i++)
		wbyte(mtime >> (8 * i) & 255);
	wbyte(level == 9 ? 2 : level == 1 ? 4 : 0);
	wbyte(3);
	if (stored_name) {
		for (i = 0; stored_name[i]; i++)
			wbyte(stored_name[i]);
		wbyte(0);
	}
	if (level <= 3)
		deflate_fast();
	else
		deflate_lazy();
	emit_block(1);
	walign();
	for (i = 0; i < 4; i++)
		wbyte(icrc >> (8 * i) & 255);
	for (i = 0; i < 4; i++)
		wbyte((uint32_t)total_in >> (8 * i) & 255);
	wflush();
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

static void report(const char *name, const char *out)
{
	unsigned long long a = decompress ? total_out : total_in, b = decompress ? total_in : total_out;
	double pct = a ? 100.0 * ((double)a - (double)b) / (double)a : 0;
	if (out)
		dprintf(2, "%s:\t%5.1f%% -- replaced with %s\n", name, pct, out);
	else
		dprintf(2, "%s:\t%5.1f%%\n", name, pct);
}

static void run_stream(int in, int out, const char *name, const char *stored, long mtime)
{
	cur_name = name;
	out_fd = out;
	in_reset(in);
	if (decompress || test)
		gunzip_stream();
	else
		gzip_stream(stored, mtime);
}

static void do_stdin(void)
{
	if (!decompress && !test && !force && isatty(1)) {
		dprintf(2, "%s: compressed data not written to a terminal. Use -f to force compression.\n", prog);
		status = 1;
		return;
	}
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s%s: %s\n", fail_nl ? "\n" : "", prog, fail_msg);
		status = 1;
		return;
	}
	run_stream(0, test ? -1 : 1, "stdin", NULL, 0);
	if (verbose && !test)
		report("stdin", NULL);
}

static void do_file(const char *arg)
{
	struct stat st;
	char *volatile name = NULL, *volatile out = NULL;
	const char *base;
	volatile int in = -1, fd = -1, created = 0;
	if (setjmp(fail_jmp)) {
		dprintf(2, "%s%s: %s\n", fail_nl ? "\n" : "", prog, fail_msg);
		status = 1;
		if (created)
			unlink(out);
		goto done;
	}
	name = strdup(arg);
	if (decompress && lstat(name, &st) < 0 && errno == ENOENT && !has_suffix(name, ".gz")) {
		char *alt = malloc(strlen(name) + 4);
		sprintf(alt, "%s.gz", name);
		if (lstat(alt, &st) == 0) {
			free(name);
			name = alt;
		} else {
			free(alt);
		}
	}
	in = open(name, O_RDONLY | O_CLOEXEC | (force ? 0 : O_NOFOLLOW));
	if (in < 0 || fstat(in, &st) < 0) {
		if (!quiet || errno != ENOENT)
			dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
		status = 1;
		goto done;
	}
	if (S_ISDIR(st.st_mode)) {
		warnx("%s is a directory -- ignored", name);
		goto done;
	}
	if (!S_ISREG(st.st_mode) && !to_stdout && !test) {
		warnx("%s is not a directory or a regular file - ignored", name);
		goto done;
	}
	cur_name = name;
	if (to_stdout || test) {
		run_stream(in, test ? -1 : 1, name, NULL, 0);
		if (verbose && !test)
			report(name, NULL);
		else if (verbose)
			dprintf(2, "%s:\t OK\n", name);
		goto done;
	}
	if (decompress) {
		size_t l = strlen(name);
		if (has_suffix(name, ".gz")) {
			out = strndup(name, l - 3);
		} else if (has_suffix(name, ".tgz")) {
			out = malloc(l + 1);
			sprintf(out, "%.*s.tar", (int)(l - 4), name);
		} else {
			warnx("%s: unknown suffix -- ignored", name);
			goto done;
		}
	} else {
		if (has_suffix(name, ".gz") || has_suffix(name, ".tgz")) {
			if (!quiet)
				dprintf(2, "%s: %s already has %s suffix -- unchanged\n", prog, name,
					has_suffix(name, ".gz") ? ".gz" : ".tgz");
			goto done;
		}
		if (st.st_nlink > 1 && !force) {
			warnx("%s has %d other link%s -- unchanged", name, (int)st.st_nlink - 1,
			      st.st_nlink > 2 ? "s" : "");
			goto done;
		}
		out = malloc(strlen(name) + 4);
		sprintf(out, "%s.gz", name);
	}
	if (force)
		unlink(out);
	fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		if (errno == EEXIST) {
			dprintf(2, "%s: %s already exists;\tnot overwritten\n", prog, out);
			if (!status)
				status = 2;
		} else {
			dprintf(2, "%s: %s: %s\n", prog, out, strerror(errno));
			status = 1;
		}
		goto done;
	}
	created = 1;
	base = strrchr(name, '/');
	run_stream(in, fd, name, no_name ? NULL : base ? base + 1 : name, no_name ? 0 : st.st_mtime);
	copy_meta(fd, &st);
	if (close(fd) < 0) {
		fd = -1;
		fail("%s: %s", out, strerror(errno));
	}
	fd = -1;
	created = 0;
	if (verbose)
		report(name, out);
	if (!keep && unlink(name) < 0)
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
done:
	if (in >= 0)
		close(in);
	if (fd >= 0)
		close(fd);
	free(name);
	free(out);
}

static void usage(void)
{
	dprintf(2, "usage: %s [-cdfkqtv1-9] [file...]\n", prog);
	exit(1);
}

static void long_opt(const char *o)
{
	if (!strcmp(o, "stdout") || !strcmp(o, "to-stdout"))
		to_stdout = 1;
	else if (!strcmp(o, "decompress") || !strcmp(o, "uncompress"))
		decompress = 1;
	else if (!strcmp(o, "force"))
		force = 1;
	else if (!strcmp(o, "keep"))
		keep = 1;
	else if (!strcmp(o, "quiet"))
		quiet = 1, verbose = 0;
	else if (!strcmp(o, "members"))
		members = test = decompress = 1;
	else if (!strcmp(o, "test"))
		test = 1;
	else if (!strcmp(o, "verbose"))
		verbose = 1, quiet = 0;
	else if (!strcmp(o, "fast"))
		level = 1;
	else if (!strcmp(o, "best"))
		level = 9;
	else if (!strcmp(o, "no-name"))
		no_name = 1;
	else if (!strcmp(o, "name"))
		no_name = 0;
	else {
		dprintf(2, "%s: unrecognized option '--%s'\n", prog, o);
		usage();
	}
}

int main(int argc, char **argv)
{
	int i, nfiles = 0, opts = 1;
	const char *b = strrchr(argv[0], '/');
	b = b ? b + 1 : argv[0];
	if (!strcmp(b, "gunzip"))
		decompress = 1;
	else if (!strcmp(b, "zcat"))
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
			long_opt(a + 2);
			continue;
		}
		for (a++; *a; a++) {
			if (*a >= '1' && *a <= '9')
				level = *a - '0';
			else if (*a == 'c')
				to_stdout = 1;
			else if (*a == 'd')
				decompress = 1;
			else if (*a == 'f')
				force = 1;
			else if (*a == 'k')
				keep = 1;
			else if (*a == 'q')
				quiet = 1, verbose = 0;
			else if (*a == 't')
				test = 1;
			else if (*a == 'v')
				verbose = 1, quiet = 0;
			else if (*a == 'n')
				no_name = 1;
			else if (*a == 'N')
				no_name = 0;
			else {
				dprintf(2, "%s: invalid option -- '%c'\n", prog, *a);
				usage();
			}
		}
	}
	if (test)
		decompress = 1;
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
