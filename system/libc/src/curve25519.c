#include <curve25519.h>
#include <hash.h>
#include <stdint.h>
#include <string.h>

typedef int64_t gf[16];

static gf D, D2, I, BX, BY, BT;
static int ready;

static void set(gf r, const gf a)
{
	int i;
	for (i = 0; i < 16; i++)
		r[i] = a[i];
}

static void small(gf r, int64_t v)
{
	memset(r, 0, sizeof(gf));
	r[0] = v & 0xffff;
	r[1] = v >> 16;
}

static void car(gf o)
{
	int64_t c;
	int i;
	for (i = 0; i < 16; i++) {
		o[i] += 1 << 16;
		c = o[i] >> 16;
		if (i < 15)
			o[i + 1] += c - 1;
		else
			o[0] += 38 * (c - 1);
		o[i] -= c * 65536;
	}
}

static void sel(gf p, gf q, int b)
{
	int64_t t, c = ~((int64_t)b - 1);
	int i;
	for (i = 0; i < 16; i++) {
		t = c & (p[i] ^ q[i]);
		p[i] ^= t;
		q[i] ^= t;
	}
}

static void pack(unsigned char *o, const gf n)
{
	gf m, t;
	int i, j, b;
	set(t, n);
	car(t);
	car(t);
	car(t);
	for (j = 0; j < 2; j++) {
		m[0] = t[0] - 0xffed;
		for (i = 1; i < 15; i++) {
			m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
			m[i - 1] &= 0xffff;
		}
		m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
		b = (m[15] >> 16) & 1;
		m[14] &= 0xffff;
		sel(t, m, 1 - b);
	}
	for (i = 0; i < 16; i++) {
		o[2 * i] = t[i] & 0xff;
		o[2 * i + 1] = t[i] >> 8;
	}
}

static int neq(const gf a, const gf b)
{
	unsigned char c[32], d[32];
	pack(c, a);
	pack(d, b);
	return !ct_equal(c, d, 32);
}

static int par(const gf a)
{
	unsigned char d[32];
	pack(d, a);
	return d[0] & 1;
}

static void unpack(gf o, const unsigned char *n)
{
	int i;
	for (i = 0; i < 16; i++)
		o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
	o[15] &= 0x7fff;
}

static void A(gf o, const gf a, const gf b)
{
	int i;
	for (i = 0; i < 16; i++)
		o[i] = a[i] + b[i];
}

static void Z(gf o, const gf a, const gf b)
{
	int i;
	for (i = 0; i < 16; i++)
		o[i] = a[i] - b[i];
}

static void M(gf o, const gf a, const gf b)
{
	int64_t t[31];
	int i, j;
	memset(t, 0, sizeof t);
	for (i = 0; i < 16; i++)
		for (j = 0; j < 16; j++)
			t[i + j] += a[i] * b[j];
	for (i = 0; i < 15; i++)
		t[i] += 38 * t[i + 16];
	for (i = 0; i < 16; i++)
		o[i] = t[i];
	car(o);
	car(o);
}

static void S(gf o, const gf a)
{
	M(o, a, a);
}

static void inv(gf o, const gf in)
{
	gf c;
	int a;
	set(c, in);
	for (a = 253; a >= 0; a--) {
		S(c, c);
		if (a != 2 && a != 4)
			M(c, c, in);
	}
	set(o, c);
}

static void pow2523(gf o, const gf in)
{
	gf c;
	int a;
	set(c, in);
	for (a = 250; a >= 0; a--) {
		S(c, c);
		if (a != 1)
			M(c, c, in);
	}
	set(o, c);
}

static void powbytes(gf o, const gf in, const unsigned char e[32])
{
	gf c;
	int a;
	small(c, 1);
	for (a = 255; a >= 0; a--) {
		S(c, c);
		if (e[a >> 3] >> (a & 7) & 1)
			M(c, c, in);
	}
	set(o, c);
}

int x25519(unsigned char out[32], const unsigned char n[32], const unsigned char p[32])
{
	unsigned char z[32], zero = 0;
	gf a, b, c, d, e, f, x, k121665;
	int i, r;
	memcpy(z, n, 32);
	z[31] = (z[31] & 127) | 64;
	z[0] &= 248;
	unpack(x, p);
	small(k121665, 121665);
	set(b, x);
	small(a, 1);
	small(c, 0);
	small(d, 1);
	for (i = 254; i >= 0; i--) {
		r = (z[i >> 3] >> (i & 7)) & 1;
		sel(a, b, r);
		sel(c, d, r);
		A(e, a, c);
		Z(a, a, c);
		A(c, b, d);
		Z(b, b, d);
		S(d, e);
		S(f, a);
		M(a, c, a);
		M(c, b, e);
		A(e, a, c);
		Z(a, a, c);
		S(b, a);
		Z(c, d, f);
		M(a, c, k121665);
		A(a, a, d);
		M(c, c, a);
		M(a, d, f);
		M(d, b, x);
		S(b, e);
		sel(a, b, r);
		sel(c, d, r);
	}
	inv(c, c);
	M(a, a, c);
	pack(out, a);
	wipe(z, sizeof z);
	for (i = 0; i < 32; i++)
		zero |= out[i];
	return zero ? 0 : -1;
}

typedef gf point[4];

static void padd(point p, point q)
{
	gf a, b, c, d, t, e, f, g, h;
	Z(a, p[1], p[0]);
	Z(t, q[1], q[0]);
	M(a, a, t);
	A(b, p[0], p[1]);
	A(t, q[0], q[1]);
	M(b, b, t);
	M(c, p[3], q[3]);
	M(c, c, D2);
	M(d, p[2], q[2]);
	A(d, d, d);
	Z(e, b, a);
	Z(f, d, c);
	A(g, d, c);
	A(h, b, a);
	M(p[0], e, f);
	M(p[1], h, g);
	M(p[2], g, f);
	M(p[3], e, h);
}

static void cswap(point p, point q, int b)
{
	int i;
	for (i = 0; i < 4; i++)
		sel(p[i], q[i], b);
}

static void ppack(unsigned char *r, point p)
{
	gf tx, ty, zi;
	inv(zi, p[2]);
	M(tx, p[0], zi);
	M(ty, p[1], zi);
	pack(r, ty);
	r[31] ^= par(tx) << 7;
}

static void scalarmult(point p, point q, const unsigned char *s)
{
	int i, b;
	small(p[0], 0);
	small(p[1], 1);
	small(p[2], 1);
	small(p[3], 0);
	for (i = 255; i >= 0; i--) {
		b = (s[i / 8] >> (i & 7)) & 1;
		cswap(p, q, b);
		padd(q, p);
		padd(p, p);
		cswap(p, q, b);
	}
}

static int unpackneg(point r, const unsigned char p[32])
{
	gf t, chk, num, den, den2, den4, den6, one, zero;
	small(one, 1);
	small(zero, 0);
	set(r[2], one);
	unpack(r[1], p);
	S(num, r[1]);
	M(den, num, D);
	Z(num, num, r[2]);
	A(den, r[2], den);
	S(den2, den);
	S(den4, den2);
	M(den6, den4, den2);
	M(t, den6, num);
	M(t, t, den);
	pow2523(t, t);
	M(t, t, num);
	M(t, t, den);
	M(t, t, den);
	M(r[0], t, den);
	S(chk, r[0]);
	M(chk, chk, den);
	if (neq(chk, num))
		M(r[0], r[0], I);
	S(chk, r[0]);
	M(chk, chk, den);
	if (neq(chk, num))
		return -1;
	if (par(r[0]) == (p[31] >> 7))
		Z(r[0], zero, r[0]);
	M(r[3], r[0], r[1]);
	return 0;
}

static void init(void)
{
	static const unsigned char quarter[32] = { 0xfb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
						   0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
						   0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x1f };
	gf t, u, zero;
	point b;
	unsigned char enc[32];
	if (ready)
		return;
	small(zero, 0);
	small(t, 121666);
	inv(t, t);
	small(u, 121665);
	M(D, u, t);
	Z(D, zero, D);
	A(D2, D, D);
	small(t, 2);
	powbytes(I, t, quarter);
	small(t, 5);
	inv(t, t);
	small(u, 4);
	M(u, u, t);
	pack(enc, u);
	unpackneg(b, enc);
	Z(BX, zero, b[0]);
	set(BY, b[1]);
	M(BT, BX, BY);
	ready = 1;
}

static void scalarbase(point p, const unsigned char *s)
{
	point q;
	set(q[0], BX);
	set(q[1], BY);
	small(q[2], 1);
	set(q[3], BT);
	scalarmult(p, q, s);
}

void x25519_base(unsigned char out[32], const unsigned char scalar[32])
{
	static const unsigned char nine[32] = { 9 };
	x25519(out, scalar, nine);
}

static const int64_t L[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
			       0xa2, 0xde, 0xf9, 0xde, 0x14, 0,	   0,	 0,    0,    0,	   0,
			       0,    0,	   0,	 0,    0,    0,	   0,	 0,    0,    0x10 };

static void modL(unsigned char *r, int64_t x[64])
{
	int64_t carry;
	int i, j;
	for (i = 63; i >= 32; --i) {
		carry = 0;
		for (j = i - 32; j < i - 12; ++j) {
			x[j] += carry - 16 * x[i] * L[j - (i - 32)];
			carry = (x[j] + 128) >> 8;
			x[j] -= carry * 256;
		}
		x[j] += carry;
		x[i] = 0;
	}
	carry = 0;
	for (j = 0; j < 32; j++) {
		x[j] += carry - (x[31] >> 4) * L[j];
		carry = x[j] >> 8;
		x[j] &= 255;
	}
	for (j = 0; j < 32; j++)
		x[j] -= carry * L[j];
	for (i = 0; i < 32; i++) {
		x[i + 1] += x[i] >> 8;
		r[i] = x[i] & 255;
	}
}

static void reduce(unsigned char *r)
{
	int64_t x[64];
	int i;
	for (i = 0; i < 64; i++)
		x[i] = r[i];
	memset(r, 0, 64);
	modL(r, x);
}

static void hash3(unsigned char out[64], const void *a, size_t al, const void *b, size_t bl, const void *c, size_t cl)
{
	struct sha512 s;
	sha512_init(&s);
	sha512_update(&s, a, al);
	sha512_update(&s, b, bl);
	sha512_update(&s, c, cl);
	sha512_final(&s, out);
}

static void expand(unsigned char d[64], const unsigned char seed[32])
{
	hash3(d, seed, 32, "", 0, "", 0);
	d[0] &= 248;
	d[31] &= 127;
	d[31] |= 64;
}

void ed25519_public(unsigned char pk[32], const unsigned char seed[32])
{
	unsigned char d[64];
	point p;
	init();
	expand(d, seed);
	scalarbase(p, d);
	ppack(pk, p);
	wipe(d, sizeof d);
}

void ed25519_sign(unsigned char sig[64], const void *msg, size_t len, const unsigned char seed[32],
		  const unsigned char pk[32])
{
	unsigned char d[64], r[64], h[64];
	int64_t x[64];
	point p;
	int i, j;
	init();
	expand(d, seed);
	hash3(r, d + 32, 32, msg, len, "", 0);
	reduce(r);
	scalarbase(p, r);
	ppack(sig, p);
	hash3(h, sig, 32, pk, 32, msg, len);
	reduce(h);
	memset(x, 0, sizeof x);
	for (i = 0; i < 32; i++)
		x[i] = r[i];
	for (i = 0; i < 32; i++)
		for (j = 0; j < 32; j++)
			x[i + j] += h[i] * (int64_t)d[j];
	modL(sig + 32, x);
	wipe(d, sizeof d);
	wipe(r, sizeof r);
	wipe(x, sizeof x);
}

int ed25519_verify(const unsigned char sig[64], const void *msg, size_t len, const unsigned char pk[32])
{
	unsigned char h[64], t[32];
	point p, q;
	int i;
	init();
	for (i = 31; i >= 0; i--) {
		if (sig[32 + i] < L[i])
			break;
		if (sig[32 + i] > L[i] || i == 0)
			return -1;
	}
	if (unpackneg(q, pk))
		return -1;
	hash3(h, sig, 32, pk, 32, msg, len);
	reduce(h);
	scalarmult(p, q, h);
	scalarbase(q, sig + 32);
	padd(p, q);
	ppack(t, p);
	return ct_equal(t, sig, 32) ? 0 : -1;
}
