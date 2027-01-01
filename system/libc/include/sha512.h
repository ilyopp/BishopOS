#ifndef _SHA512_H
#define _SHA512_H

#include <stddef.h>
#include <stdint.h>

struct sha512 {
	uint64_t h[8];
	uint64_t len;
	unsigned char buf[128];
	size_t n, out;
};

void sha512_init(struct sha512 *);
void sha384_init(struct sha512 *);
void sha512_update(struct sha512 *, const void *, size_t);
void sha512_final(struct sha512 *, unsigned char *);

#endif
