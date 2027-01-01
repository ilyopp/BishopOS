#include <stdio.h>
#include <string.h>

static void base(const char *s, const char *suf)
{
	size_t n = strlen(s), b, sl;
	while (n > 1 && s[n - 1] == '/')
		n--;
	b = n;
	while (b && s[b - 1] != '/')
		b--;
	if (n == 1 && *s == '/') {
		puts("/");
		return;
	}
	sl = suf ? strlen(suf) : 0;
	if (sl && n - b > sl && !strncmp(s + n - sl, suf, sl))
		n -= sl;
	printf("%.*s\n", (int)(n - b), s + b);
}

int main(int argc, char **argv)
{
	int i, multi = 0;
	const char *suf = NULL;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "-a"))
			multi = 1;
		else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
			suf = argv[++i];
			multi = 1;
		} else if (!strncmp(argv[i], "-s", 2) && argv[i][2]) {
			suf = argv[i] + 2;
			multi = 1;
		} else if (!strncmp(argv[i], "--suffix=", 9)) {
			suf = argv[i] + 9;
			multi = 1;
		} else if (!strcmp(argv[i], "--multiple"))
			multi = 1;
		else {
			dprintf(2, "basename: invalid option -- '%s'\n", argv[i] + 1);
			return 1;
		}
	}
	if (i >= argc) {
		dprintf(2, "basename: missing operand\n");
		return 1;
	}
	if (!multi) {
		if (argc - i > 2) {
			dprintf(2, "basename: extra operand '%s'\n", argv[i + 2]);
			return 1;
		}
		base(argv[i], argc - i == 2 ? argv[i + 1] : NULL);
		return 0;
	}
	for (; i < argc; i++)
		base(argv[i], suf);
	return 0;
}
