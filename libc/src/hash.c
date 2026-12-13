#include <hash.h>
#include <string.h>

size_t hash_size(int alg)
{
	return alg == HASH_MD5 ? 16 : alg == HASH_SHA1 ? 20 : alg == HASH_SHA256 ? 32 : alg == HASH_SHA384 ? 48 : 64;
}

static size_t block_size(int alg)
{
	return alg == HASH_SHA256 || alg == HASH_SHA1 || alg == HASH_MD5 ? 64 : 128;
}

void hash_init(struct hash *h, int alg)
{
	h->alg = alg;
	if (alg == HASH_MD5)
		md5_init(&h->u.m5);
	else if (alg == HASH_SHA1)
		sha1_init(&h->u.s1);
	else if (alg == HASH_SHA256)
		sha256_init(&h->u.s256);
	else if (alg == HASH_SHA384)
		sha384_init(&h->u.s512);
	else
		sha512_init(&h->u.s512);
}

void hash_update(struct hash *h, const void *p, size_t n)
{
	if (h->alg == HASH_MD5)
		md5_update(&h->u.m5, p, n);
	else if (h->alg == HASH_SHA1)
		sha1_update(&h->u.s1, p, n);
	else if (h->alg == HASH_SHA256)
		sha256_update(&h->u.s256, p, n);
	else
		sha512_update(&h->u.s512, p, n);
}

void hash_final(struct hash *h, unsigned char *out)
{
	if (h->alg == HASH_MD5)
		md5_final(&h->u.m5, out);
	else if (h->alg == HASH_SHA1)
		sha1_final(&h->u.s1, out);
	else if (h->alg == HASH_SHA256)
		sha256_final(&h->u.s256, out);
	else
		sha512_final(&h->u.s512, out);
	wipe(&h->u, sizeof h->u);
}

void hash_once(int alg, const void *p, size_t n, unsigned char *out)
{
	struct hash h;
	hash_init(&h, alg);
	hash_update(&h, p, n);
	hash_final(&h, out);
}

void hmac_init(struct hmac *m, int alg, const void *key, size_t keylen)
{
	unsigned char k[128];
	size_t bs = block_size(alg), i;
	memset(k, 0, sizeof k);
	if (keylen > bs)
		hash_once(alg, key, keylen, k);
	else
		memcpy(k, key, keylen);
	for (i = 0; i < bs; i++)
		k[i] ^= 0x36;
	hash_init(&m->in, alg);
	hash_update(&m->in, k, bs);
	for (i = 0; i < bs; i++)
		k[i] ^= 0x36 ^ 0x5c;
	hash_init(&m->out, alg);
	hash_update(&m->out, k, bs);
	wipe(k, sizeof k);
}

void hmac_update(struct hmac *m, const void *p, size_t n)
{
	hash_update(&m->in, p, n);
}

void hmac_final(struct hmac *m, unsigned char *out)
{
	unsigned char d[HASH_MAX];
	hash_final(&m->in, d);
	hash_update(&m->out, d, hash_size(m->out.alg));
	hash_final(&m->out, out);
	wipe(d, sizeof d);
}

void hmac_once(int alg, const void *key, size_t keylen, const void *p, size_t n, unsigned char *out)
{
	struct hmac m;
	hmac_init(&m, alg, key, keylen);
	hmac_update(&m, p, n);
	hmac_final(&m, out);
}

void hkdf_extract(int alg, const void *salt, size_t saltlen, const void *ikm, size_t ikmlen, unsigned char *prk)
{
	unsigned char zero[HASH_MAX] = { 0 };
	if (!salt || !saltlen)
		hmac_once(alg, zero, hash_size(alg), ikm, ikmlen, prk);
	else
		hmac_once(alg, salt, saltlen, ikm, ikmlen, prk);
}

int hkdf_expand(int alg, const unsigned char *prk, const void *info, size_t infolen, unsigned char *out, size_t len)
{
	unsigned char t[HASH_MAX];
	size_t hl = hash_size(alg), tl = 0, k;
	unsigned char c = 0;
	if (len > 255 * hl)
		return -1;
	while (len) {
		struct hmac m;
		c++;
		hmac_init(&m, alg, prk, hl);
		hmac_update(&m, t, tl);
		hmac_update(&m, info, infolen);
		hmac_update(&m, &c, 1);
		hmac_final(&m, t);
		tl = hl;
		k = len < hl ? len : hl;
		memcpy(out, t, k);
		out += k;
		len -= k;
	}
	wipe(t, sizeof t);
	return 0;
}

int ct_equal(const void *a, const void *b, size_t n)
{
	const volatile unsigned char *x = a, *y = b;
	unsigned char d = 0;
	size_t i;
	for (i = 0; i < n; i++)
		d |= x[i] ^ y[i];
	return d == 0;
}

void wipe(void *p, size_t n)
{
	volatile unsigned char *v = p;
	while (n--)
		*v++ = 0;
}
