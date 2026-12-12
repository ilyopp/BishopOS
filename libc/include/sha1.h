#ifndef _SHA1_H
#define _SHA1_H

#include <stddef.h>
#include <stdint.h>

struct sha1 {
	uint32_t h[5];
	uint64_t len;
	unsigned char buf[64];
	size_t n;
};

void sha1_init(struct sha1 *);
void sha1_update(struct sha1 *, const void *, size_t);
void sha1_final(struct sha1 *, unsigned char *);

#endif
