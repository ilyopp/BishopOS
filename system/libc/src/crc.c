#include <crc.h>

static uint32_t t32[8][256];
static uint64_t t64[8][256];
static int ready32, ready64;

static void init32(void)
{
	int i, j;
	for (i = 0; i < 256; i++) {
		uint32_t c = i;
		for (j = 0; j < 8; j++)
			c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
		t32[0][i] = c;
	}
	for (i = 0; i < 256; i++)
		for (j = 1; j < 8; j++)
			t32[j][i] = (t32[j - 1][i] >> 8) ^ t32[0][t32[j - 1][i] & 255];
	ready32 = 1;
}

static void init64(void)
{
	int i, j;
	for (i = 0; i < 256; i++) {
		uint64_t c = i;
		for (j = 0; j < 8; j++)
			c = c & 1 ? 0xc96c5795d7870f42ull ^ (c >> 1) : c >> 1;
		t64[0][i] = c;
	}
	for (i = 0; i < 256; i++)
		for (j = 1; j < 8; j++)
			t64[j][i] = (t64[j - 1][i] >> 8) ^ t64[0][t64[j - 1][i] & 255];
	ready64 = 1;
}

uint32_t crc32(uint32_t crc, const void *data, size_t len)
{
	const unsigned char *p = data;
	if (!ready32)
		init32();
	crc = ~crc;
	while (len >= 8) {
		uint32_t a = crc ^ (p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
		crc = t32[7][a & 255] ^ t32[6][a >> 8 & 255] ^ t32[5][a >> 16 & 255] ^ t32[4][a >> 24] ^
		      t32[3][p[4]] ^ t32[2][p[5]] ^ t32[1][p[6]] ^ t32[0][p[7]];
		p += 8;
		len -= 8;
	}
	while (len--)
		crc = t32[0][(crc ^ *p++) & 255] ^ crc >> 8;
	return ~crc;
}

uint64_t crc64(uint64_t crc, const void *data, size_t len)
{
	const unsigned char *p = data;
	if (!ready64)
		init64();
	crc = ~crc;
	while (len >= 8) {
		uint64_t a = crc ^ ((uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 24 |
				    (uint64_t)p[4] << 32 | (uint64_t)p[5] << 40 | (uint64_t)p[6] << 48 | (uint64_t)p[7] << 56);
		crc = t64[7][a & 255] ^ t64[6][a >> 8 & 255] ^ t64[5][a >> 16 & 255] ^ t64[4][a >> 24 & 255] ^
		      t64[3][a >> 32 & 255] ^ t64[2][a >> 40 & 255] ^ t64[1][a >> 48 & 255] ^ t64[0][a >> 56];
		p += 8;
		len -= 8;
	}
	while (len--)
		crc = t64[0][(crc ^ *p++) & 255] ^ crc >> 8;
	return ~crc;
}
