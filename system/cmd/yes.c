#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char buf[8192];
	size_t n = 0, l = 0;
	int i;
	if (argc < 2) {
		buf[0] = 'y';
		buf[1] = '\n';
		l = 2;
	} else
		for (i = 1; i < argc; i++) {
			size_t a = strlen(argv[i]);
			if (l + a + 1 > sizeof buf / 2)
				break;
			memcpy(buf + l, argv[i], a);
			l += a;
			buf[l++] = i + 1 < argc ? ' ' : '\n';
		}
	for (n = l; n + l <= sizeof buf; n += l)
		memcpy(buf + n, buf, l);
	while (write(1, buf, n) > 0)
		;
	return 1;
}
