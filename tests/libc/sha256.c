#include <sha256.h>
#include <stdio.h>
#include <string.h>

static void run(const char *msg, size_t len, size_t step)
{
	struct sha256 s;
	unsigned char d[32];
	char hex[65];
	size_t i;
	sha256_init(&s);
	for (i = 0; i < len; i += step)
		sha256_update(&s, msg + i, len - i < step ? len - i : step);
	sha256_final(&s, d);
	sha256_hex(d, hex);
	printf("%zu %zu %s\n", len, step, hex);
}

int main(void)
{
	static char big[200000];
	size_t steps[] = { 1, 3, 63, 64, 65, 1000, 200000 };
	size_t i, j;
	run("", 0, 1);
	run("abc", 3, 1);
	run("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, 7);
	for (i = 0; i < sizeof big; i++)
		big[i] = (char)(i * 7 + i / 251);
	for (i = 0; i < sizeof steps / sizeof *steps; i++)
		for (j = 0; j < 4; j++) {
			size_t lens[] = { 55, 64, 119, sizeof big };
			run(big, lens[j], steps[i]);
		}
	return 0;
}
