#include <arpa/inet.h>
#include <stdio.h>

int main(void)
{
	static const unsigned char a[][16] = {
		{ 0 }, { [15] = 1 }, { 0x20, 1, 0xd, 0xb8, [15] = 1 }, { 0x20, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1 },
		{ 0xfe, 0x80 }, { [10] = 0xff, 0xff, 10, 0, 2, 15 }, { 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0, 8 },
		{ 0, 1, 0, 0, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0, 8 }, { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
	};
	char s[INET6_ADDRSTRLEN];
	for (unsigned i = 0; i < sizeof a / sizeof *a; i++)
		puts(inet_ntop(AF_INET6, a[i], s, sizeof s));
	puts(inet_ntop(AF_INET6, a[8], s, 8) ? "fits" : "too small");
	return 0;
}
