#ifndef _CURVE25519_H
#define _CURVE25519_H

#include <stddef.h>

int x25519(unsigned char out[32], const unsigned char scalar[32], const unsigned char point[32]);
void x25519_base(unsigned char out[32], const unsigned char scalar[32]);

void ed25519_public(unsigned char pk[32], const unsigned char seed[32]);
void ed25519_sign(unsigned char sig[64], const void *msg, size_t len, const unsigned char seed[32],
		  const unsigned char pk[32]);
int ed25519_verify(const unsigned char sig[64], const void *msg, size_t len, const unsigned char pk[32]);

#endif
