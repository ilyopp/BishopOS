#include <hash.h>
#include <pk.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAXK 256

struct mont {
	int k;
	uint32_t n0, n[MAXK], r2[MAXK];
};

static int from_bytes(uint32_t *a, int k, const unsigned char *p, size_t len)
{
	size_t i;
	memset(a, 0, 4 * k);
	for (i = 0; i < len; i++) {
		size_t bit = 8 * (len - 1 - i);
		if (!p[i])
			continue;
		if (bit / 32 >= (size_t)k)
			return -1;
		a[bit / 32] |= (uint32_t)p[i] << (bit % 32);
	}
	return 0;
}

static void to_bytes(unsigned char *p, size_t len, const uint32_t *a)
{
	size_t i;
	for (i = 0; i < len; i++) {
		size_t bit = 8 * (len - 1 - i);
		p[i] = a[bit / 32] >> (bit % 32);
	}
}

static int cmp(const uint32_t *a, const uint32_t *b, int k)
{
	while (k--)
		if (a[k] != b[k])
			return a[k] < b[k] ? -1 : 1;
	return 0;
}

static int is_zero(const uint32_t *a, int k)
{
	while (k--)
		if (a[k])
			return 0;
	return 1;
}

static uint32_t sub(uint32_t *r, const uint32_t *a, const uint32_t *b, int k)
{
	uint64_t borrow = 0;
	int i;
	for (i = 0; i < k; i++) {
		uint64_t d = (uint64_t)a[i] - b[i] - borrow;
		r[i] = d;
		borrow = d >> 63;
	}
	return borrow;
}

static uint32_t add(uint32_t *r, const uint32_t *a, const uint32_t *b, int k)
{
	uint64_t c = 0;
	int i;
	for (i = 0; i < k; i++) {
		c += (uint64_t)a[i] + b[i];
		r[i] = c;
		c >>= 32;
	}
	return c;
}

static void mul(const struct mont *m, uint32_t *r, const uint32_t *a, const uint32_t *b)
{
	uint32_t t[MAXK + 2];
	int i, j, k = m->k;
	memset(t, 0, 4 * (k + 2));
	for (i = 0; i < k; i++) {
		uint64_t c = 0;
		uint32_t q;
		for (j = 0; j < k; j++) {
			c += t[j] + (uint64_t)a[j] * b[i];
			t[j] = c;
			c >>= 32;
		}
		c += t[k];
		t[k] = c;
		t[k + 1] = c >> 32;
		q = t[0] * m->n0;
		c = (t[0] + (uint64_t)q * m->n[0]) >> 32;
		for (j = 1; j < k; j++) {
			c += t[j] + (uint64_t)q * m->n[j];
			t[j - 1] = c;
			c >>= 32;
		}
		c += t[k];
		t[k - 1] = c;
		t[k] = t[k + 1] + (c >> 32);
	}
	if (t[k] || cmp(t, m->n, k) >= 0)
		sub(t, t, m->n, k);
	memcpy(r, t, 4 * k);
}

static int mont_init(struct mont *m, const unsigned char *n, size_t len)
{
	uint32_t x, r[MAXK];
	int i;
	while (len && !*n)
		n++, len--;
	if (!len || len > 4 * MAXK || !(n[len - 1] & 1))
		return -1;
	m->k = (len + 3) / 4;
	from_bytes(m->n, m->k, n, len);
	x = m->n[0];
	for (i = 0; i < 5; i++)
		x *= 2 - m->n[0] * x;
	m->n0 = -x;
	memset(r, 0, sizeof r);
	r[0] = 1;
	for (i = 0; i < 64 * m->k; i++) {
		uint32_t c = add(r, r, r, m->k);
		if (c || cmp(r, m->n, m->k) >= 0)
			sub(r, r, m->n, m->k);
	}
	memcpy(m->r2, r, 4 * m->k);
	return 0;
}

static void to_mont(const struct mont *m, uint32_t *r, const uint32_t *a)
{
	mul(m, r, a, m->r2);
}

static void from_mont(const struct mont *m, uint32_t *r, const uint32_t *a)
{
	uint32_t one[MAXK] = { 1 };
	mul(m, r, a, one);
}

static void modexp(const struct mont *m, uint32_t *r, const uint32_t *base, const unsigned char *e, size_t elen)
{
	uint32_t acc[MAXK], b[MAXK], one[MAXK] = { 1 };
	size_t i;
	int bit;
	to_mont(m, b, base);
	to_mont(m, acc, one);
	for (i = 0; i < elen; i++)
		for (bit = 7; bit >= 0; bit--) {
			mul(m, acc, acc, acc);
			if (e[i] >> bit & 1)
				mul(m, acc, acc, b);
		}
	from_mont(m, r, acc);
}

static const unsigned char *digest_info(int alg, size_t *len)
{
	static const unsigned char s256[] = { 0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
					      0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
	static const unsigned char s384[] = { 0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
					      0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30 };
	static const unsigned char s512[] = { 0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
					      0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40 };
	static const unsigned char s1[] = { 0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14 };
	*len = alg == HASH_SHA1 ? 15 : 19;
	return alg == HASH_SHA1 ? s1 : alg == HASH_SHA256 ? s256 : alg == HASH_SHA384 ? s384 : s512;
}

static void mgf1(int alg, const unsigned char *seed, size_t slen, unsigned char *out, size_t len)
{
	unsigned char d[HASH_MAX], c[4];
	uint32_t i;
	size_t hl = hash_size(alg), k;
	for (i = 0; len; i++) {
		struct hash h;
		c[0] = i >> 24, c[1] = i >> 16, c[2] = i >> 8, c[3] = i;
		hash_init(&h, alg);
		hash_update(&h, seed, slen);
		hash_update(&h, c, 4);
		hash_final(&h, d);
		k = len < hl ? len : hl;
		for (size_t j = 0; j < k; j++)
			out[j] ^= d[j];
		out += k;
		len -= k;
	}
}

int rsa_verify(const unsigned char *n, size_t nlen, const unsigned char *e, size_t elen, int pss, int alg,
	       const unsigned char *digest, const unsigned char *sig, size_t siglen)
{
	struct mont *m = malloc(sizeof *m);
	uint32_t s[MAXK], v[MAXK];
	unsigned char *em = NULL;
	size_t hl = hash_size(alg), k, bits, i;
	int ok = -1;
	if (!m)
		return -1;
	while (elen && !*e)
		e++, elen--;
	if (mont_init(m, n, nlen) || !elen || elen > 8)
		goto out;
	while (nlen && !*n)
		n++, nlen--;
	k = nlen;
	for (bits = 8 * k; !(n[(8 * k - bits) / 8] & (0x80 >> ((8 * k - bits) % 8))); bits--)
		;
	if (bits < 1024 || siglen != k || from_bytes(s, m->k, sig, siglen) || cmp(s, m->n, m->k) >= 0)
		goto out;
	modexp(m, v, s, e, elen);
	em = malloc(k);
	if (!em)
		goto out;
	to_bytes(em, k, v);
	if (!pss) {
		size_t dl;
		const unsigned char *di = digest_info(alg, &dl);
		if (k < dl + hl + 11 || em[0] != 0 || em[1] != 1)
			goto out;
		for (i = 2; i < k - dl - hl - 1; i++)
			if (em[i] != 0xff)
				goto out;
		if (em[i] != 0 || memcmp(em + i + 1, di, dl) || !ct_equal(em + i + 1 + dl, digest, hl))
			goto out;
		ok = 0;
	} else {
		size_t embits = bits - 1, emlen = (embits + 7) / 8, dblen;
		unsigned char *p = em + (k - emlen), h2[HASH_MAX], zeros[8] = { 0 };
		struct hash h;
		if (k > emlen && em[0])
			goto out;
		if (emlen < hl + 2 || p[emlen - 1] != 0xbc)
			goto out;
		dblen = emlen - hl - 1;
		if (p[0] & (0xff00 >> (8 * emlen - embits)))
			goto out;
		mgf1(alg, p + dblen, hl, p, dblen);
		p[0] &= 0xff >> (8 * emlen - embits);
		for (i = 0; i < dblen && !p[i]; i++)
			;
		if (i == dblen || p[i] != 1)
			goto out;
		i++;
		hash_init(&h, alg);
		hash_update(&h, zeros, 8);
		hash_update(&h, digest, hl);
		hash_update(&h, p + i, dblen - i);
		hash_final(&h, h2);
		if (!ct_equal(h2, p + dblen, hl))
			goto out;
		ok = 0;
	}
out:
	free(em);
	free(m);
	return ok;
}

struct curve {
	int bytes;
	const char *p, *n, *b, *gx, *gy;
};

static const struct curve curves[] = {
	{ 32, "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff",
	  "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551",
	  "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b",
	  "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296",
	  "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5" },
	{ 48,
	  "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffffff0000000000000000ffffffff",
	  "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973",
	  "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac656398d8a2ed19d2a85c8edd3ec2aef",
	  "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7",
	  "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f" },
};

#define EK 12

struct ec {
	struct mont p, n;
	uint32_t b[EK], three[EK];
	int k, bytes;
};

struct pt {
	uint32_t x[EK], y[EK], z[EK];
};

static void unhex(unsigned char *out, const char *s, int bytes)
{
	int i;
	for (i = 0; i < bytes; i++) {
		int hi = s[2 * i] <= '9' ? s[2 * i] - '0' : s[2 * i] - 'a' + 10;
		int lo = s[2 * i + 1] <= '9' ? s[2 * i + 1] - '0' : s[2 * i + 1] - 'a' + 10;
		out[i] = hi << 4 | lo;
	}
}

static void fadd(const struct ec *c, uint32_t *r, const uint32_t *a, const uint32_t *b)
{
	if (add(r, a, b, c->k) || cmp(r, c->p.n, c->k) >= 0)
		sub(r, r, c->p.n, c->k);
}

static void fsub(const struct ec *c, uint32_t *r, const uint32_t *a, const uint32_t *b)
{
	if (sub(r, a, b, c->k))
		add(r, r, c->p.n, c->k);
}

static void fmul(const struct ec *c, uint32_t *r, const uint32_t *a, const uint32_t *b)
{
	mul(&c->p, r, a, b);
}

static void dbl(const struct ec *c, struct pt *r, const struct pt *p)
{
	uint32_t delta[EK], gamma[EK], beta[EK], alpha[EK], t[EK], u[EK];
	if (is_zero(p->z, c->k)) {
		*r = *p;
		return;
	}
	fmul(c, delta, p->z, p->z);
	fmul(c, gamma, p->y, p->y);
	fmul(c, beta, p->x, gamma);
	fsub(c, t, p->x, delta);
	fadd(c, u, p->x, delta);
	fmul(c, alpha, t, u);
	fmul(c, alpha, alpha, c->three);
	fadd(c, t, p->y, p->z);
	fmul(c, t, t, t);
	fsub(c, t, t, gamma);
	fsub(c, r->z, t, delta);
	fmul(c, t, alpha, alpha);
	fadd(c, u, beta, beta);
	fadd(c, u, u, u);
	fadd(c, u, u, u);
	fsub(c, r->x, t, u);
	fadd(c, u, beta, beta);
	fadd(c, u, u, u);
	fsub(c, u, u, r->x);
	fmul(c, u, alpha, u);
	fmul(c, gamma, gamma, gamma);
	fadd(c, gamma, gamma, gamma);
	fadd(c, gamma, gamma, gamma);
	fadd(c, gamma, gamma, gamma);
	fsub(c, r->y, u, gamma);
}

static void padd(const struct ec *c, struct pt *r, const struct pt *p, const struct pt *q)
{
	uint32_t z1z1[EK], z2z2[EK], u1[EK], u2[EK], s1[EK], s2[EK], h[EK], i[EK], j[EK], rr[EK], v[EK], t[EK];
	struct pt o;
	if (is_zero(p->z, c->k)) {
		*r = *q;
		return;
	}
	if (is_zero(q->z, c->k)) {
		*r = *p;
		return;
	}
	fmul(c, z1z1, p->z, p->z);
	fmul(c, z2z2, q->z, q->z);
	fmul(c, u1, p->x, z2z2);
	fmul(c, u2, q->x, z1z1);
	fmul(c, s1, p->y, q->z);
	fmul(c, s1, s1, z2z2);
	fmul(c, s2, q->y, p->z);
	fmul(c, s2, s2, z1z1);
	fsub(c, h, u2, u1);
	fsub(c, rr, s2, s1);
	if (is_zero(h, c->k)) {
		if (is_zero(rr, c->k))
			dbl(c, r, p);
		else
			memset(r, 0, sizeof *r);
		return;
	}
	fadd(c, i, h, h);
	fmul(c, i, i, i);
	fmul(c, j, h, i);
	fadd(c, rr, rr, rr);
	fmul(c, v, u1, i);
	fmul(c, o.x, rr, rr);
	fsub(c, o.x, o.x, j);
	fsub(c, o.x, o.x, v);
	fsub(c, o.x, o.x, v);
	fsub(c, t, v, o.x);
	fmul(c, o.y, rr, t);
	fmul(c, t, s1, j);
	fadd(c, t, t, t);
	fsub(c, o.y, o.y, t);
	fadd(c, t, p->z, q->z);
	fmul(c, t, t, t);
	fsub(c, t, t, z1z1);
	fsub(c, t, t, z2z2);
	fmul(c, o.z, t, h);
	*r = o;
}

static void smul(const struct ec *c, struct pt *r, const struct pt *p, const uint32_t *s)
{
	struct pt acc;
	int i;
	memset(&acc, 0, sizeof acc);
	for (i = 32 * c->k - 1; i >= 0; i--) {
		dbl(c, &acc, &acc);
		if (s[i / 32] >> (i % 32) & 1)
			padd(c, &acc, &acc, p);
	}
	*r = acc;
}

static int on_curve(const struct ec *c, const uint32_t *x, const uint32_t *y)
{
	uint32_t l[EK], r[EK];
	fmul(c, l, y, y);
	fmul(c, r, x, x);
	fmul(c, r, r, x);
	fsub(c, r, r, x);
	fsub(c, r, r, x);
	fsub(c, r, r, x);
	fadd(c, r, r, c->b);
	return cmp(l, r, c->k) == 0;
}

static int der_int(const unsigned char **p, const unsigned char *end, uint32_t *out, int k, int bytes)
{
	const unsigned char *q = *p;
	size_t len;
	if (end - q < 2 || q[0] != 2 || q[1] > 0x7f)
		return -1;
	len = q[1];
	q += 2;
	if (!len || (size_t)(end - q) < len || (q[0] & 0x80) || (len > 1 && !q[0] && !(q[1] & 0x80)))
		return -1;
	if (!q[0])
		q++, len--;
	if (len > (size_t)bytes || from_bytes(out, k, q, len))
		return -1;
	*p = q + len;
	return 0;
}

int ecdsa_verify(int curve, const unsigned char *pub, size_t publen, const unsigned char *digest, size_t dlen,
		 const unsigned char *sig, size_t siglen)
{
	const struct curve *cv;
	struct ec *c;
	unsigned char buf[48];
	uint32_t r[EK], s[EK], e[EK], w[EK], u1[EK], u2[EK], t[EK], one[EK] = { 1 };
	const unsigned char *q, *end = sig + siglen;
	struct pt g, pq, a, b;
	int ok = -1, k;
	size_t nb;
	if (curve != CURVE_P256 && curve != CURVE_P384)
		return -1;
	cv = &curves[curve];
	c = calloc(1, sizeof *c);
	if (!c)
		return -1;
	c->bytes = cv->bytes;
	k = c->k = cv->bytes / 4;
	unhex(buf, cv->p, cv->bytes);
	mont_init(&c->p, buf, cv->bytes);
	unhex(buf, cv->n, cv->bytes);
	mont_init(&c->n, buf, cv->bytes);
	if (publen != 1 + 2 * (size_t)cv->bytes || pub[0] != 4)
		goto out;
	if (siglen < 2 || sig[0] != 0x30 || sig[1] > 0x7f || (size_t)sig[1] + 2 != siglen)
		goto out;
	q = sig + 2;
	if (der_int(&q, end, r, k, cv->bytes) || der_int(&q, end, s, k, cv->bytes) || q != end)
		goto out;
	if (is_zero(r, k) || is_zero(s, k) || cmp(r, c->n.n, k) >= 0 || cmp(s, c->n.n, k) >= 0)
		goto out;
	nb = dlen < (size_t)cv->bytes ? dlen : (size_t)cv->bytes;
	from_bytes(e, k, digest, nb);
	if (cmp(e, c->n.n, k) >= 0)
		sub(e, e, c->n.n, k);
	{
		unsigned char nm2[48];
		uint32_t two[EK] = { 2 }, nn[EK];
		sub(nn, c->n.n, two, k);
		to_bytes(nm2, cv->bytes, nn);
		modexp(&c->n, w, s, nm2, cv->bytes);
	}
	to_mont(&c->n, t, w);
	mul(&c->n, u1, e, t);
	mul(&c->n, u2, r, t);
	unhex(buf, cv->b, cv->bytes);
	from_bytes(t, k, buf, cv->bytes);
	to_mont(&c->p, c->b, t);
	memset(t, 0, sizeof t);
	t[0] = 3;
	to_mont(&c->p, c->three, t);
	unhex(buf, cv->gx, cv->bytes);
	from_bytes(t, k, buf, cv->bytes);
	to_mont(&c->p, g.x, t);
	unhex(buf, cv->gy, cv->bytes);
	from_bytes(t, k, buf, cv->bytes);
	to_mont(&c->p, g.y, t);
	to_mont(&c->p, g.z, one);
	from_bytes(t, k, pub + 1, cv->bytes);
	if (cmp(t, c->p.n, k) >= 0)
		goto out;
	to_mont(&c->p, pq.x, t);
	from_bytes(t, k, pub + 1 + cv->bytes, cv->bytes);
	if (cmp(t, c->p.n, k) >= 0)
		goto out;
	to_mont(&c->p, pq.y, t);
	to_mont(&c->p, pq.z, one);
	if (!on_curve(c, pq.x, pq.y))
		goto out;
	smul(c, &a, &g, u1);
	smul(c, &b, &pq, u2);
	padd(c, &a, &a, &b);
	if (is_zero(a.z, k))
		goto out;
	{
		unsigned char pm2[48];
		uint32_t two[EK] = { 2 }, pp[EK], zi[EK], zz[EK], ax[EK];
		sub(pp, c->p.n, two, k);
		to_bytes(pm2, cv->bytes, pp);
		from_mont(&c->p, zz, a.z);
		modexp(&c->p, zi, zz, pm2, cv->bytes);
		to_mont(&c->p, zz, zi);
		fmul(c, zz, zz, zz);
		fmul(c, ax, a.x, zz);
		from_mont(&c->p, ax, ax);
		if (cmp(ax, c->n.n, k) >= 0)
			sub(ax, ax, c->n.n, k);
		ok = cmp(ax, r, k) == 0 ? 0 : -1;
	}
out:
	free(c);
	return ok;
}
