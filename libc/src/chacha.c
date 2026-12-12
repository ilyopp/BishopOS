#include <aead.h>
#include <hash.h>
#include <string.h>

#define ROTL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define QR(a, b, c, d) \
	a += b, d ^= a, d = ROTL(d, 16), c += d, b ^= c, b = ROTL(b, 12), \
	a += b, d ^= a, d = ROTL(d, 8), c += d, b ^= c, b = ROTL(b, 7)

static uint32_t le32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(unsigned char *p, uint32_t v)
{
	p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24;
}

static void block(const uint32_t in[16], unsigned char out[64])
{
	uint32_t x[16];
	int i;
	memcpy(x, in, sizeof x);
	for (i = 0; i < 10; i++) {
		QR(x[0], x[4], x[8], x[12]);
		QR(x[1], x[5], x[9], x[13]);
		QR(x[2], x[6], x[10], x[14]);
		QR(x[3], x[7], x[11], x[15]);
		QR(x[0], x[5], x[10], x[15]);
		QR(x[1], x[6], x[11], x[12]);
		QR(x[2], x[7], x[8], x[13]);
		QR(x[3], x[4], x[9], x[14]);
	}
	for (i = 0; i < 16; i++)
		put32(out + 4 * i, x[i] + in[i]);
	wipe(x, sizeof x);
}

void chacha20_xor(const unsigned char key[32], const unsigned char nonce[12], uint32_t counter, const void *in,
		  size_t len, unsigned char *out)
{
	const unsigned char *p = in;
	uint32_t s[16];
	unsigned char ks[64];
	size_t i;
	s[0] = 0x61707865, s[1] = 0x3320646e, s[2] = 0x79622d32, s[3] = 0x6b206574;
	for (i = 0; i < 8; i++)
		s[4 + i] = le32(key + 4 * i);
	s[12] = counter;
	for (i = 0; i < 3; i++)
		s[13 + i] = le32(nonce + 4 * i);
	while (len) {
		size_t k = len < 64 ? len : 64;
		block(s, ks);
		s[12]++;
		for (i = 0; i < k; i++)
			out[i] = p[i] ^ ks[i];
		p += k, out += k, len -= k;
	}
	wipe(s, sizeof s);
	wipe(ks, sizeof ks);
}

struct poly {
	uint32_t r[5], h[5], pad[4];
	unsigned char buf[16];
	size_t n;
};

static void poly_init(struct poly *st, const unsigned char key[32])
{
	st->r[0] = le32(key) & 0x3ffffff;
	st->r[1] = (le32(key + 3) >> 2) & 0x3ffff03;
	st->r[2] = (le32(key + 6) >> 4) & 0x3ffc0ff;
	st->r[3] = (le32(key + 9) >> 6) & 0x3f03fff;
	st->r[4] = (le32(key + 12) >> 8) & 0x00fffff;
	memset(st->h, 0, sizeof st->h);
	st->pad[0] = le32(key + 16), st->pad[1] = le32(key + 20);
	st->pad[2] = le32(key + 24), st->pad[3] = le32(key + 28);
	st->n = 0;
}

static void poly_blocks(struct poly *st, const unsigned char *m, size_t bytes, uint32_t hibit)
{
	uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
	uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
	uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4], c;
	uint64_t d0, d1, d2, d3, d4;
	for (; bytes >= 16; bytes -= 16, m += 16) {
		h0 += le32(m) & 0x3ffffff;
		h1 += (le32(m + 3) >> 2) & 0x3ffffff;
		h2 += (le32(m + 6) >> 4) & 0x3ffffff;
		h3 += (le32(m + 9) >> 6) & 0x3ffffff;
		h4 += (le32(m + 12) >> 8) | hibit;
		d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
		d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
		d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
		d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
		d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
		c = d0 >> 26, h0 = d0 & 0x3ffffff;
		d1 += c, c = d1 >> 26, h1 = d1 & 0x3ffffff;
		d2 += c, c = d2 >> 26, h2 = d2 & 0x3ffffff;
		d3 += c, c = d3 >> 26, h3 = d3 & 0x3ffffff;
		d4 += c, c = d4 >> 26, h4 = d4 & 0x3ffffff;
		h0 += c * 5, c = h0 >> 26, h0 &= 0x3ffffff;
		h1 += c;
	}
	st->h[0] = h0, st->h[1] = h1, st->h[2] = h2, st->h[3] = h3, st->h[4] = h4;
}

static void poly_update(struct poly *st, const void *data, size_t len)
{
	const unsigned char *m = data;
	if (st->n) {
		size_t k = 16 - st->n < len ? 16 - st->n : len;
		memcpy(st->buf + st->n, m, k);
		st->n += k, m += k, len -= k;
		if (st->n < 16)
			return;
		poly_blocks(st, st->buf, 16, 1 << 24);
		st->n = 0;
	}
	poly_blocks(st, m, len & ~(size_t)15, 1 << 24);
	m += len & ~(size_t)15;
	memcpy(st->buf, m, len & 15);
	st->n = len & 15;
}

static void poly_pad(struct poly *st)
{
	if (st->n) {
		memset(st->buf + st->n, 0, 16 - st->n);
		poly_blocks(st, st->buf, 16, 1 << 24);
		st->n = 0;
	}
}

static void poly_final(struct poly *st, unsigned char tag[16])
{
	uint32_t h0, h1, h2, h3, h4, c, g0, g1, g2, g3, g4, mask;
	uint64_t f;
	if (st->n) {
		st->buf[st->n++] = 1;
		memset(st->buf + st->n, 0, 16 - st->n);
		poly_blocks(st, st->buf, 16, 0);
	}
	h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
	c = h1 >> 26, h1 &= 0x3ffffff;
	h2 += c, c = h2 >> 26, h2 &= 0x3ffffff;
	h3 += c, c = h3 >> 26, h3 &= 0x3ffffff;
	h4 += c, c = h4 >> 26, h4 &= 0x3ffffff;
	h0 += c * 5, c = h0 >> 26, h0 &= 0x3ffffff;
	h1 += c;
	g0 = h0 + 5, c = g0 >> 26, g0 &= 0x3ffffff;
	g1 = h1 + c, c = g1 >> 26, g1 &= 0x3ffffff;
	g2 = h2 + c, c = g2 >> 26, g2 &= 0x3ffffff;
	g3 = h3 + c, c = g3 >> 26, g3 &= 0x3ffffff;
	g4 = h4 + c - (1 << 26);
	mask = (g4 >> 31) - 1;
	g0 &= mask, g1 &= mask, g2 &= mask, g3 &= mask, g4 &= mask;
	mask = ~mask;
	h0 = (h0 & mask) | g0, h1 = (h1 & mask) | g1, h2 = (h2 & mask) | g2;
	h3 = (h3 & mask) | g3, h4 = (h4 & mask) | g4;
	h0 = (h0 | h1 << 26);
	h1 = (h1 >> 6 | h2 << 20);
	h2 = (h2 >> 12 | h3 << 14);
	h3 = (h3 >> 18 | h4 << 8);
	f = (uint64_t)h0 + st->pad[0], put32(tag, f);
	f = (uint64_t)h1 + st->pad[1] + (f >> 32), put32(tag + 4, f);
	f = (uint64_t)h2 + st->pad[2] + (f >> 32), put32(tag + 8, f);
	f = (uint64_t)h3 + st->pad[3] + (f >> 32), put32(tag + 12, f);
	wipe(st, sizeof *st);
}

void poly1305(const unsigned char key[32], const void *m, size_t len, unsigned char tag[16])
{
	struct poly st;
	poly_init(&st, key);
	poly_update(&st, m, len);
	poly_final(&st, tag);
}

void __chachapoly_tag(const unsigned char key[32], const unsigned char nonce[12], const void *ad, size_t adlen,
		      const void *ct, size_t len, unsigned char tag[16])
{
	unsigned char otk[64] = { 0 }, lens[16];
	struct poly st;
	int i;
	chacha20_xor(key, nonce, 0, otk, 64, otk);
	poly_init(&st, otk);
	poly_update(&st, ad, adlen);
	poly_pad(&st);
	poly_update(&st, ct, len);
	poly_pad(&st);
	for (i = 0; i < 8; i++) {
		lens[i] = (uint64_t)adlen >> (8 * i);
		lens[8 + i] = (uint64_t)len >> (8 * i);
	}
	poly_update(&st, lens, 16);
	poly_final(&st, tag);
	wipe(otk, sizeof otk);
}
