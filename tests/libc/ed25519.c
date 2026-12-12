#include <curve25519.h>
#include <stdio.h>
#include <string.h>

static void hex(const char *tag, int n, const unsigned char *p, size_t len)
{
	size_t i;
	printf("%s %d ", tag, n);
	for (i = 0; i < len; i++)
		printf("%02x", p[i]);
	printf("\n");
}

int main(void)
{
	static unsigned char msg[300];
	unsigned char seed[32], pk[32], sig[64], a[32], b[32], pa[32], pb[32], s1[32], s2[32];
	unsigned x = 11;
	int i, k, ok = 1;
	for (i = 0; i < 300; i++) {
		x = x * 1103515245 + 12345;
		msg[i] = x >> 16;
	}
	for (k = 0; k < 4; k++) {
		memcpy(seed, msg + 40 * k, 32);
		ed25519_public(pk, seed);
		hex("pk", k, pk, 32);
		ed25519_sign(sig, msg + 100, 37 * k, seed, pk);
		hex("sig", k, sig, 64);
		if (ed25519_verify(sig, msg + 100, 37 * k, pk))
			ok = 0;
		sig[k * 9] ^= 4;
		if (!ed25519_verify(sig, msg + 100, 37 * k, pk))
			ok = 0;
		sig[k * 9] ^= 4;
		sig[63] ^= 0x10;
		if (!ed25519_verify(sig, msg + 100, 37 * k, pk))
			ok = 0;
	}
	printf("verify %d\n", ok);
	for (k = 0; k < 4; k++) {
		memcpy(a, msg + 50 + 20 * k, 32);
		memcpy(b, msg + 170 + 20 * k, 32);
		x25519_base(pa, a);
		x25519_base(pb, b);
		hex("xpub", k, pa, 32);
		x25519(s1, a, pb);
		x25519(s2, b, pa);
		hex("shared", k, s1, 32);
		printf("same %d\n", !memcmp(s1, s2, 32));
	}
	memset(b, 0, 32);
	printf("zero %d\n", x25519(s1, a, b));
	return 0;
}
