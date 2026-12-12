#include <hash.h>
#include <stdio.h>
#include <string.h>

static void hex(const char *tag, const unsigned char *p, size_t n)
{
	size_t i;
	printf("%s ", tag);
	for (i = 0; i < n; i++)
		printf("%02x", p[i]);
	printf("\n");
}

int main(void)
{
	static unsigned char data[1000];
	unsigned char out[HASH_MAX], okm[82];
	unsigned x = 1;
	int alg, i;
	size_t lens[] = { 0, 1, 3, 55, 56, 63, 64, 111, 112, 113, 127, 128, 129, 255, 1000 };
	for (i = 0; i < 1000; i++) {
		x = x * 1103515245 + 12345;
		data[i] = x >> 16;
	}
	for (alg = 0; alg < 3; alg++)
		for (i = 0; i < 15; i++) {
			char tag[32];
			struct hash h;
			size_t k;
			hash_init(&h, alg);
			for (k = 0; k < lens[i]; k += 7)
				hash_update(&h, data + k, lens[i] - k < 7 ? lens[i] - k : 7);
			hash_final(&h, out);
			snprintf(tag, sizeof tag, "h%d/%zu", alg, lens[i]);
			hex(tag, out, hash_size(alg));
			hmac_once(alg, data, lens[i] % 200, data + 500, lens[i] / 2, out);
			snprintf(tag, sizeof tag, "m%d/%zu", alg, lens[i]);
			hex(tag, out, hash_size(alg));
		}
	{
		unsigned char ikm[22], salt[13], info[10], prk[32];
		memset(ikm, 0x0b, 22);
		for (i = 0; i < 13; i++)
			salt[i] = i;
		for (i = 0; i < 10; i++)
			info[i] = 0xf0 + i;
		hkdf_extract(HASH_SHA256, salt, 13, ikm, 22, prk);
		hex("prk", prk, 32);
		hkdf_expand(HASH_SHA256, prk, info, 10, okm, 42);
		hex("okm", okm, 42);
		hkdf_extract(HASH_SHA384, NULL, 0, ikm, 22, out);
		hkdf_expand(HASH_SHA384, out, "", 0, okm, 82);
		hex("okm384", okm, 82);
		printf("too long %d\n", hkdf_expand(HASH_SHA256, prk, "", 0, okm, 255 * 32 + 1));
	}
	printf("ct %d %d\n", ct_equal("abc", "abc", 3), ct_equal("abc", "abd", 3));
	return 0;
}
