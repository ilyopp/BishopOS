#ifndef _AEAD_H
#define _AEAD_H

#include <stddef.h>
#include <stdint.h>

enum { AEAD_AES128_GCM, AEAD_AES256_GCM, AEAD_CHACHA20_POLY1305 };

#define AEAD_TAG 16
#define AEAD_NONCE 12

struct aead {
	int type;
	union {
		unsigned char chacha[32];
		struct {
			unsigned char rk[240];
			int rounds;
			uint64_t hh, hl;
		} gcm;
	} k;
};

size_t aead_keylen(int type);
int aead_init(struct aead *, int type, const unsigned char *key);
void aead_seal(const struct aead *, const unsigned char *nonce, const void *ad, size_t adlen, const void *in, size_t len,
	       unsigned char *out);
int aead_open(const struct aead *, const unsigned char *nonce, const void *ad, size_t adlen, const void *in, size_t len,
	      unsigned char *out);

void chacha20_xor(const unsigned char key[32], const unsigned char nonce[12], uint32_t counter, const void *in,
		  size_t len, unsigned char *out);
void poly1305(const unsigned char key[32], const void *, size_t, unsigned char tag[16]);
int aes_expand(const unsigned char *key, size_t keylen, unsigned char rk[240]);
void aes_encrypt(const unsigned char *rk, int rounds, unsigned char *blocks, size_t n);
void aes_decrypt(const unsigned char *rk, int rounds, unsigned char *blocks, size_t n);

#endif
