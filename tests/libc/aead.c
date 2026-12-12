#include <aead.h>
#include <stdio.h>
#include <string.h>

extern int __aes_ni;

static void hex(const char *tag, int n1, const unsigned char *p, size_t n)
{
	size_t i;
	printf("%s %d ", tag, n1);
	for (i = 0; i < n; i++)
		printf("%02x", p[i]);
	printf("\n");
}

static unsigned char data[2048], out[2048 + 16], back[2048];

int main(void)
{
	static const int lens[] = { 0, 1, 15, 16, 17, 63, 64, 65, 511, 512, 513, 1000 };
	unsigned char key[32], nonce[12], tag[16];
	struct aead a;
	unsigned x = 7;
	int i, t, ok = 1, n;
	for (i = 0; i < 2048; i++) {
		x = x * 1103515245 + 12345;
		data[i] = x >> 16;
	}
	memcpy(key, data + 100, 32);
	memcpy(nonce, data + 200, 12);
	for (t = 0; t < 3; t++) {
		const char *name = t == 0 ? "gcm128" : t == 1 ? "gcm256" : "chacha";
		aead_init(&a, t, key);
		for (i = 0; i < 12; i++) {
			aead_seal(&a, nonce, NULL, 0, data + 300, lens[i], out);
			hex(name, lens[i], out, lens[i]);
			aead_seal(&a, nonce, data + 300, lens[i], NULL, 0, out);
			hex(name, -lens[i], out, 16);
		}
	}
	for (i = 0; i < 12; i++) {
		poly1305(key, data + 300, lens[i], tag);
		hex("poly", lens[i], tag, 16);
	}
	memset(key, 0, 32);
	memset(nonce, 0, 12);
	aead_init(&a, AEAD_AES128_GCM, key);
	aead_seal(&a, nonce, NULL, 0, NULL, 0, out);
	hex("tc1", 0, out, 16);
	aead_seal(&a, nonce, NULL, 0, key, 16, out);
	hex("tc2", 0, out, 32);
	{
		static const char pt[] = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
					 "future, sunscreen would be it.";
		unsigned char ad[12] = { 0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7 };
		unsigned char n2[12] = { 7, 0, 0, 0, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47 };
		for (i = 0; i < 32; i++)
			key[i] = 0x80 + i;
		aead_init(&a, AEAD_CHACHA20_POLY1305, key);
		aead_seal(&a, n2, ad, 12, pt, 114, out);
		hex("rfc8439", 114, out + 114, 16);
	}
	memcpy(key, data + 100, 32);
	for (t = 0; t < 3; t++) {
		aead_init(&a, t, key);
		for (i = 0; i < 12; i++) {
			n = lens[i];
			aead_seal(&a, nonce, data, 13, data + 300, n, out);
			if (aead_open(&a, nonce, data, 13, out, n + 16, back) || memcmp(back, data + 300, n))
				ok = 0;
			out[n ? n - 1 : n] ^= 1;
			if (!aead_open(&a, nonce, data, 13, out, n + 16, back))
				ok = 0;
			out[n ? n - 1 : n] ^= 1;
			if (!aead_open(&a, nonce, data, 12, out, n + 16, back))
				ok = 0;
		}
		if (aead_open(&a, nonce, NULL, 0, out, 15, back) != -1)
			ok = 0;
	}
	printf("roundtrip %d\n", ok);
	for (t = 0; t < 2; t++) {
		unsigned char ni[1024 + 16];
		ok = 1;
		for (i = 0; i < 12; i++) {
			__aes_ni = -1;
			aead_init(&a, t, key);
			aead_seal(&a, nonce, data, 7, data + 300, lens[i], ni);
			__aes_ni = 0;
			aead_init(&a, t, key);
			aead_seal(&a, nonce, data, 7, data + 300, lens[i], out);
			if (memcmp(ni, out, lens[i] + 16))
				ok = 0;
		}
		printf("soft %d %d\n", t, ok);
	}
	return 0;
}
