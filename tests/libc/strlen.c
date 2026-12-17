#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

int main(void)
{
	char *m = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), *p;
	int a, n, bad = 0;
	munmap(m + 4096, 4096);
	for (a = 0; a < 16; a++)
		for (n = 0; n < 64; n++) {
			memset(m, 'x', 4096);
			p = m + a;
			p[n] = 0;
			bad += strlen(p) != n;
			memset(m, n & 1 ? 0x80 : 0xff, 4096);
			p = m + 4095 - n;
			p[n] = 0;
			bad += strlen(p) != n;
		}
	printf("bad %d\n", bad);
	return 0;
}
