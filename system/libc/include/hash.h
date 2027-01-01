#ifndef _HASH_H
#define _HASH_H

#include <sha256.h>
#include <sha512.h>
#include <sha1.h>
#include <md5.h>

enum { HASH_SHA256, HASH_SHA384, HASH_SHA512, HASH_SHA1, HASH_MD5 };

#define HASH_MAX 64

struct hash {
	int alg;
	union {
		struct sha256 s256;
		struct sha512 s512;
		struct sha1 s1;
		struct md5 m5;
	} u;
};

struct hmac {
	struct hash in, out;
};

size_t hash_size(int alg);
void hash_init(struct hash *, int alg);
void hash_update(struct hash *, const void *, size_t);
void hash_final(struct hash *, unsigned char *);
void hash_once(int alg, const void *, size_t, unsigned char *);

void hmac_init(struct hmac *, int alg, const void *key, size_t keylen);
void hmac_update(struct hmac *, const void *, size_t);
void hmac_final(struct hmac *, unsigned char *);
void hmac_once(int alg, const void *key, size_t keylen, const void *, size_t, unsigned char *);

void hkdf_extract(int alg, const void *salt, size_t saltlen, const void *ikm, size_t ikmlen, unsigned char *prk);
int hkdf_expand(int alg, const unsigned char *prk, const void *info, size_t infolen, unsigned char *out, size_t len);

int ct_equal(const void *, const void *, size_t);
void wipe(void *, size_t);

#endif
