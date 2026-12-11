#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	int i = 1;
	if (argc > 1 && !strcmp(argv[1], "--"))
		argc--, argv++;
	if (argc < 2) {
		dprintf(2, "dirname: missing operand\n");
		return 1;
	}
	for (; i < argc; i++) {
		char *s = argv[i];
		size_t n = strlen(s);
		while (n > 1 && s[n - 1] == '/')
			n--;
		while (n && s[n - 1] != '/')
			n--;
		if (!n) {
			puts(*s == '/' ? "/" : ".");
			continue;
		}
		while (n > 1 && s[n - 1] == '/')
			n--;
		printf("%.*s\n", (int)n, s);
	}
	return 0;
}
