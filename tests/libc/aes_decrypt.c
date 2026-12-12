#include <aead.h>
#include <stdio.h>
#include <string.h>

static void hex(const unsigned char *p, int n)
{
	while (n--)
		printf("%02x", *p++);
	printf("\n");
}

int main(void)
{
	unsigned char key[32], rk[240], b[16], pt[16];
	int i, len;
	for (i = 0; i < 32; i++)
		key[i] = i;
	for (i = 0; i < 16; i++)
		pt[i] = i * 0x11;
	for (len = 16; len <= 32; len += 8) {
		int rounds = len / 4 + 6;
		aes_expand(key, len, rk);
		memcpy(b, pt, 16);
		aes_encrypt(rk, rounds, b, 1);
		hex(b, 16);
		aes_decrypt(rk, rounds, b, 1);
		printf("%s\n", memcmp(b, pt, 16) ? "bad" : "back");
	}
	return 0;
}
