#ifndef _PK_H
#define _PK_H

#include <stddef.h>

enum { CURVE_P256, CURVE_P384 };

int rsa_verify(const unsigned char *n, size_t nlen, const unsigned char *e, size_t elen, int pss, int hash_alg,
	       const unsigned char *digest, const unsigned char *sig, size_t siglen);
int ecdsa_verify(int curve, const unsigned char *pub, size_t publen, const unsigned char *digest, size_t dlen,
		 const unsigned char *sig, size_t siglen);

#endif
