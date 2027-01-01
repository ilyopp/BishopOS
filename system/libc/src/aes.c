#include <aead.h>
#include <hash.h>
#include <string.h>

#define B1 0x0101010101010101ull

static uint64_t xt(uint64_t x)
{
	return ((x & 0x7f7f7f7f7f7f7f7full) << 1) ^ (((x >> 7) & B1) * 0x1b);
}

static uint64_t gmul(uint64_t a, uint64_t b)
{
	uint64_t r = 0;
	int i;
	for (i = 0; i < 8; i++) {
		r ^= a & (((b >> i) & B1) * 0xff);
		a = xt(a);
	}
	return r;
}

static uint64_t rotl8(uint64_t x, int k)
{
	return ((x << k) & (B1 * ((0xff << k) & 0xff))) | ((x >> (8 - k)) & (B1 * (0xff >> (8 - k))));
}

static uint64_t sub(uint64_t x)
{
	uint64_t a = x;
	int i;
	for (i = 0; i < 6; i++)
		a = gmul(gmul(a, a), x);
	a = gmul(a, a);
	return a ^ rotl8(a, 1) ^ rotl8(a, 2) ^ rotl8(a, 3) ^ rotl8(a, 4) ^ (B1 * 0x63);
}

static uint64_t load64le(const unsigned char *p)
{
	uint64_t v = 0;
	int i;
	for (i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

static void store64le(unsigned char *p, uint64_t v)
{
	int i;
	for (i = 0; i < 8; i++)
		p[i] = v >> (8 * i);
}

static uint64_t rot_rows(uint64_t x, int k)
{
	return ((x >> (8 * k)) & (0xffffffffull >> (8 * k)) * 0x0000000100000001ull) |
	       ((x << (32 - 8 * k)) & ((0xffffffffull << (32 - 8 * k)) & 0xffffffffull) * 0x0000000100000001ull);
}

static void soft_block(const unsigned char *rk, int rounds, unsigned char *s)
{
	unsigned char t[16];
	uint64_t a, b;
	int r, i;
	for (i = 0; i < 16; i++)
		s[i] ^= rk[i];
	for (r = 1; r <= rounds; r++) {
		a = sub(load64le(s));
		b = sub(load64le(s + 8));
		store64le(t, a);
		store64le(t + 8, b);
		for (i = 0; i < 16; i++)
			s[i] = t[(i & 3) + 4 * (((i >> 2) + (i & 3)) & 3)];
		if (r < rounds) {
			a = load64le(s);
			b = load64le(s + 8);
			a = xt(a ^ rot_rows(a, 1)) ^ rot_rows(a, 1) ^ rot_rows(a, 2) ^ rot_rows(a, 3);
			b = xt(b ^ rot_rows(b, 1)) ^ rot_rows(b, 1) ^ rot_rows(b, 2) ^ rot_rows(b, 3);
			store64le(s, a);
			store64le(s + 8, b);
		}
		for (i = 0; i < 16; i++)
			s[i] ^= rk[16 * r + i];
	}
	wipe(t, sizeof t);
}

int __aesni_ok(void);
void __aesni_encrypt(const unsigned char *rk, int rounds, unsigned char *blocks, size_t n);

int __aes_ni = -1;

void aes_encrypt(const unsigned char *rk, int rounds, unsigned char *blocks, size_t n)
{
	if (__aes_ni < 0)
		__aes_ni = __aesni_ok();
	if (__aes_ni) {
		if (n)
			__aesni_encrypt(rk, rounds, blocks, n);
		return;
	}
	for (; n; n--, blocks += 16)
		soft_block(rk, rounds, blocks);
}

int aes_expand(const unsigned char *key, size_t keylen, unsigned char rk[240])
{
	int nk = keylen / 4, rounds = nk + 6, i, total;
	unsigned char rcon = 1;
	if (keylen != 16 && keylen != 24 && keylen != 32)
		return -1;
	total = 4 * (rounds + 1);
	memcpy(rk, key, keylen);
	for (i = nk; i < total; i++) {
		unsigned char w[8] = { 0 };
		memcpy(w, rk + 4 * (i - 1), 4);
		if (i % nk == 0) {
			unsigned char c = w[0];
			w[0] = w[1], w[1] = w[2], w[2] = w[3], w[3] = c;
			store64le(w, sub(load64le(w)));
			w[0] ^= rcon;
			rcon = (rcon << 1) ^ ((rcon >> 7) * 0x1b);
		} else if (nk > 6 && i % nk == 4) {
			store64le(w, sub(load64le(w)));
		}
		rk[4 * i] = rk[4 * (i - nk)] ^ w[0];
		rk[4 * i + 1] = rk[4 * (i - nk) + 1] ^ w[1];
		rk[4 * i + 2] = rk[4 * (i - nk) + 2] ^ w[2];
		rk[4 * i + 3] = rk[4 * (i - nk) + 3] ^ w[3];
	}
	return rounds;
}

static uint64_t be64(const unsigned char *p)
{
	uint64_t v = 0;
	int i;
	for (i = 0; i < 8; i++)
		v = v << 8 | p[i];
	return v;
}

static void putbe64(unsigned char *p, uint64_t v)
{
	int i;
	for (i = 0; i < 8; i++)
		p[i] = v >> (56 - 8 * i);
}

struct ghash {
	uint64_t h0, h1, y0, y1;
	unsigned char buf[16];
};

static uint64_t rev64(uint64_t x)
{
	x = (x & 0x5555555555555555ull) << 1 | (x >> 1 & 0x5555555555555555ull);
	x = (x & 0x3333333333333333ull) << 2 | (x >> 2 & 0x3333333333333333ull);
	x = (x & 0x0f0f0f0f0f0f0f0full) << 4 | (x >> 4 & 0x0f0f0f0f0f0f0f0full);
	x = (x & 0x00ff00ff00ff00ffull) << 8 | (x >> 8 & 0x00ff00ff00ff00ffull);
	x = (x & 0x0000ffff0000ffffull) << 16 | (x >> 16 & 0x0000ffff0000ffffull);
	return x << 32 | x >> 32;
}

static uint64_t bmul64(uint64_t x, uint64_t y)
{
	uint64_t x0 = x & 0x1111111111111111ull, x1 = x & 0x2222222222222222ull;
	uint64_t x2 = x & 0x4444444444444444ull, x3 = x & 0x8888888888888888ull;
	uint64_t y0 = y & 0x1111111111111111ull, y1 = y & 0x2222222222222222ull;
	uint64_t y2 = y & 0x4444444444444444ull, y3 = y & 0x8888888888888888ull;
	uint64_t z0 = (x0 * y0) ^ (x1 * y3) ^ (x2 * y2) ^ (x3 * y1);
	uint64_t z1 = (x0 * y1) ^ (x1 * y0) ^ (x2 * y3) ^ (x3 * y2);
	uint64_t z2 = (x0 * y2) ^ (x1 * y1) ^ (x2 * y0) ^ (x3 * y3);
	uint64_t z3 = (x0 * y3) ^ (x1 * y2) ^ (x2 * y1) ^ (x3 * y0);
	return (z0 & 0x1111111111111111ull) | (z1 & 0x2222222222222222ull) | (z2 & 0x4444444444444444ull) |
	       (z3 & 0x8888888888888888ull);
}

static void clmul(uint64_t x, uint64_t y, uint64_t *lo, uint64_t *hi)
{
	*lo = bmul64(x, y);
	*hi = rev64(bmul64(rev64(x), rev64(y))) >> 1;
}

static void gh_block(struct ghash *g, const unsigned char *p)
{
	uint64_t a0 = g->y0 ^ rev64(be64(p)), a1 = g->y1 ^ rev64(be64(p + 8));
	uint64_t l0, l1, h0, h1, m0, m1, c0, c1, c2, c3;
	clmul(a0, g->h0, &l0, &l1);
	clmul(a1, g->h1, &h0, &h1);
	clmul(a0 ^ a1, g->h0 ^ g->h1, &m0, &m1);
	m0 ^= l0 ^ h0;
	m1 ^= l1 ^ h1;
	c0 = l0, c1 = l1 ^ m0, c2 = h0 ^ m1, c3 = h1;
	c1 ^= c3 ^ (c3 << 1) ^ (c3 << 2) ^ (c3 << 7);
	c2 ^= (c3 >> 63) ^ (c3 >> 62) ^ (c3 >> 57);
	c0 ^= c2 ^ (c2 << 1) ^ (c2 << 2) ^ (c2 << 7);
	c1 ^= (c2 >> 63) ^ (c2 >> 62) ^ (c2 >> 57);
	g->y0 = c0, g->y1 = c1;
}

static void gh_update(struct ghash *g, const void *data, size_t len)
{
	const unsigned char *p = data;
	for (; len >= 16; len -= 16, p += 16)
		gh_block(g, p);
	if (len) {
		memset(g->buf, 0, 16);
		memcpy(g->buf, p, len);
		gh_block(g, g->buf);
	}
}

static void gcm_tag(const struct aead *a, const unsigned char *nonce, const void *ad, size_t adlen, const void *ct,
		    size_t len, unsigned char tag[16])
{
	struct ghash g;
	unsigned char j0[16], lens[16];
	int i;
	memset(&g, 0, sizeof g);
	g.h0 = rev64(a->k.gcm.hh), g.h1 = rev64(a->k.gcm.hl);
	gh_update(&g, ad, adlen);
	gh_update(&g, ct, len);
	putbe64(lens, (uint64_t)adlen * 8);
	putbe64(lens + 8, (uint64_t)len * 8);
	gh_block(&g, lens);
	memcpy(j0, nonce, 12);
	j0[12] = j0[13] = j0[14] = 0, j0[15] = 1;
	aes_encrypt(a->k.gcm.rk, a->k.gcm.rounds, j0, 1);
	putbe64(lens, rev64(g.y0));
	putbe64(lens + 8, rev64(g.y1));
	for (i = 0; i < 16; i++)
		tag[i] = j0[i] ^ lens[i];
	wipe(&g, sizeof g);
}

static void gcm_ctr(const struct aead *a, const unsigned char *nonce, const unsigned char *in, size_t len,
		    unsigned char *out)
{
	unsigned char ks[16 * 32];
	uint32_t ctr = 2;
	size_t i, k, nb;
	while (len) {
		k = len < sizeof ks ? len : sizeof ks;
		nb = (k + 15) / 16;
		for (i = 0; i < nb; i++, ctr++) {
			memcpy(ks + 16 * i, nonce, 12);
			ks[16 * i + 12] = ctr >> 24, ks[16 * i + 13] = ctr >> 16;
			ks[16 * i + 14] = ctr >> 8, ks[16 * i + 15] = ctr;
		}
		aes_encrypt(a->k.gcm.rk, a->k.gcm.rounds, ks, nb);
		for (i = 0; i < k; i++)
			out[i] = in[i] ^ ks[i];
		in += k, out += k, len -= k;
	}
	wipe(ks, sizeof ks);
}

void __chachapoly_tag(const unsigned char key[32], const unsigned char nonce[12], const void *ad, size_t adlen,
		      const void *ct, size_t len, unsigned char tag[16]);

size_t aead_keylen(int type)
{
	return type == AEAD_AES128_GCM ? 16 : 32;
}

int aead_init(struct aead *a, int type, const unsigned char *key)
{
	unsigned char h[16] = { 0 };
	memset(a, 0, sizeof *a);
	a->type = type;
	if (type == AEAD_CHACHA20_POLY1305) {
		memcpy(a->k.chacha, key, 32);
		return 0;
	}
	if (type != AEAD_AES128_GCM && type != AEAD_AES256_GCM)
		return -1;
	a->k.gcm.rounds = aes_expand(key, aead_keylen(type), a->k.gcm.rk);
	aes_encrypt(a->k.gcm.rk, a->k.gcm.rounds, h, 1);
	a->k.gcm.hh = be64(h);
	a->k.gcm.hl = be64(h + 8);
	wipe(h, sizeof h);
	return 0;
}

void aead_seal(const struct aead *a, const unsigned char *nonce, const void *ad, size_t adlen, const void *in, size_t len,
	       unsigned char *out)
{
	if (a->type == AEAD_CHACHA20_POLY1305) {
		chacha20_xor(a->k.chacha, nonce, 1, in, len, out);
		__chachapoly_tag(a->k.chacha, nonce, ad, adlen, out, len, out + len);
	} else {
		gcm_ctr(a, nonce, in, len, out);
		gcm_tag(a, nonce, ad, adlen, out, len, out + len);
	}
}

int aead_open(const struct aead *a, const unsigned char *nonce, const void *ad, size_t adlen, const void *in, size_t len,
	      unsigned char *out)
{
	unsigned char tag[16];
	int ok;
	if (len < AEAD_TAG)
		return -1;
	len -= AEAD_TAG;
	if (a->type == AEAD_CHACHA20_POLY1305)
		__chachapoly_tag(a->k.chacha, nonce, ad, adlen, in, len, tag);
	else
		gcm_tag(a, nonce, ad, adlen, in, len, tag);
	ok = ct_equal(tag, (const unsigned char *)in + len, AEAD_TAG);
	if (!ok)
		return -1;
	if (a->type == AEAD_CHACHA20_POLY1305)
		chacha20_xor(a->k.chacha, nonce, 1, in, len, out);
	else
		gcm_ctr(a, nonce, in, len, out);
	return 0;
}

static unsigned char gm(unsigned char a, unsigned char b)
{
	unsigned char r = 0;
	while (b) {
		if (b & 1)
			r ^= a;
		a = (a << 1) ^ ((a >> 7) * 0x1b);
		b >>= 1;
	}
	return r;
}

void aes_decrypt(const unsigned char *rk, int rounds, unsigned char *blocks, size_t n)
{
	static unsigned char inv[256];
	static int ready;
	unsigned char t[16];
	int r, i, c;
	if (!ready) {
		for (i = 0; i < 256; i++)
			inv[sub((uint64_t)i) & 0xff] = i;
		ready = 1;
	}
	for (; n; n--, blocks += 16) {
		unsigned char *s = blocks;
		for (i = 0; i < 16; i++)
			s[i] ^= rk[16 * rounds + i];
		for (r = rounds - 1; r >= 0; r--) {
			for (i = 0; i < 16; i++)
				t[i] = inv[s[(i & 3) + 4 * (((i >> 2) - (i & 3)) & 3)]];
			for (i = 0; i < 16; i++)
				s[i] = t[i] ^ rk[16 * r + i];
			if (r)
				for (c = 0; c < 16; c += 4) {
					unsigned char a0 = s[c], a1 = s[c + 1], a2 = s[c + 2], a3 = s[c + 3];
					s[c] = gm(a0, 14) ^ gm(a1, 11) ^ gm(a2, 13) ^ gm(a3, 9);
					s[c + 1] = gm(a0, 9) ^ gm(a1, 14) ^ gm(a2, 11) ^ gm(a3, 13);
					s[c + 2] = gm(a0, 13) ^ gm(a1, 9) ^ gm(a2, 14) ^ gm(a3, 11);
					s[c + 3] = gm(a0, 11) ^ gm(a1, 13) ^ gm(a2, 9) ^ gm(a3, 14);
				}
		}
	}
	wipe(t, sizeof t);
}
