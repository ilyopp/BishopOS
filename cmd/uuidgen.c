#include <stdio.h>
#include <sys/random.h>

int main(void)
{
	unsigned char u[16];
	int i;
	if (getrandom(u, sizeof u, 0) != (ssize_t)sizeof u) {
		perror("uuidgen");
		return 1;
	}
	u[6] = (u[6] & 0x0f) | 0x40;
	u[8] = (u[8] & 0x3f) | 0x80;
	for (i = 0; i < 16; i++)
		printf("%02x%s", u[i], i == 3 || i == 5 || i == 7 || i == 9 ? "-" : "");
	putchar('\n');
	return 0;
}
