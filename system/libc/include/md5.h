#ifndef _MD5_H
#define _MD5_H
#include <stddef.h>
#include <stdint.h>

struct md5 {
	uint32_t h[4];
	uint64_t len;
	unsigned char buf[64];
	size_t n;
};

void md5_init(struct md5 *);
void md5_update(struct md5 *, const void *, size_t);
void md5_final(struct md5 *, unsigned char *);

#endif
