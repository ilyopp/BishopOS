#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t table[256];

int main(int argc, char **argv)
{
	unsigned char buf[65536];
	int i, k, status = 0;
	for (i = 0; i < 256; i++) {
		uint32_t c = (uint32_t)i << 24;
		for (k = 0; k < 8; k++)
			c = c & 0x80000000u ? c << 1 ^ 0x04c11db7u : c << 1;
		table[i] = c;
	}
	i = 1;
	do {
		const char *name = i < argc ? argv[i] : NULL;
		FILE *f = name && strcmp(name, "-") ? fopen(name, "rb") : stdin;
		uint32_t crc = 0;
		unsigned long long len = 0, l;
		size_t n;
		if (!f) {
			fprintf(stderr, "cksum: %s: %s\n", name, strerror(errno));
			status = 1;
			continue;
		}
		while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
			size_t j;
			for (j = 0; j < n; j++)
				crc = crc << 8 ^ table[(crc >> 24 ^ buf[j]) & 0xff];
			len += n;
		}
		for (l = len; l; l >>= 8)
			crc = crc << 8 ^ table[(crc >> 24 ^ (l & 0xff)) & 0xff];
		crc = ~crc;
		if (name)
			printf("%u %llu %s\n", crc, len, name);
		else
			printf("%u %llu\n", crc, len);
		if (f != stdin)
			fclose(f);
	} while (++i < argc);
	return status;
}
