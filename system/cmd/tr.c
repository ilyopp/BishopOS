#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int class_has(const char *name, int c)
{
	if (!strcmp(name, "alpha")) return isalpha(c);
	if (!strcmp(name, "digit")) return isdigit(c);
	if (!strcmp(name, "alnum")) return isalnum(c);
	if (!strcmp(name, "upper")) return isupper(c);
	if (!strcmp(name, "lower")) return islower(c);
	if (!strcmp(name, "space")) return isspace(c);
	if (!strcmp(name, "blank")) return c == ' ' || c == '\t';
	if (!strcmp(name, "punct")) return ispunct(c);
	if (!strcmp(name, "print")) return isprint(c);
	if (!strcmp(name, "graph")) return isgraph(c);
	if (!strcmp(name, "cntrl")) return iscntrl(c);
	if (!strcmp(name, "xdigit")) return isxdigit(c);
	return -1;
}

static int escape(const char **p)
{
	const char *s = *p;
	int c = (unsigned char)*s++;
	if (c == '\\' && *s) {
		c = (unsigned char)*s++;
		switch (c) {
		case 'n': c = '\n'; break;
		case 't': c = '\t'; break;
		case 'r': c = '\r'; break;
		case 'a': c = '\a'; break;
		case 'b': c = '\b'; break;
		case 'f': c = '\f'; break;
		case 'v': c = '\v'; break;
		case '\\': c = '\\'; break;
		default:
			if (c >= '0' && c <= '7') {
				int n = c - '0', k;
				for (k = 0; k < 2 && *s >= '0' && *s <= '7'; k++)
					n = n * 8 + (*s++ - '0');
				c = n & 255;
			}
		}
	}
	*p = s;
	return c;
}

static int expand(const char *spec, unsigned char *out)
{
	int n = 0;
	const char *p = spec;
	while (*p && n < 4096) {
		if (p[0] == '[' && p[1] == ':') {
			const char *end = strstr(p + 2, ":]");
			char name[16];
			int c;
			if (end && end - p - 2 < (int)sizeof name) {
				memcpy(name, p + 2, end - p - 2);
				name[end - p - 2] = 0;
				if (class_has(name, 'a') >= 0) {
					for (c = 0; c < 256 && n < 4096; c++)
						if (class_has(name, c))
							out[n++] = c;
					p = end + 2;
					continue;
				}
			}
		}
		{
			int a = escape(&p);
			if (p[0] == '-' && p[1]) {
				const char *q = p + 1;
				int b = escape(&q);
				if (b >= a) {
					for (; a <= b && n < 4096; a++)
						out[n++] = a;
					p = q;
					continue;
				}
			}
			out[n++] = a;
		}
	}
	return n;
}

int main(int argc, char **argv)
{
	int del = 0, squeeze = 0, comp = 0, i, n1 = 0, n2 = 0, c, last = -1;
	unsigned char s1[4096], s2[4096], map[256], in1[256] = { 0 }, in2[256] = { 0 };
	static char obuf[65536];
	size_t olen = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *f;
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (f = argv[i] + 1; *f; f++)
			if (*f == 'd')
				del = 1;
			else if (*f == 's')
				squeeze = 1;
			else if (*f == 'c' || *f == 'C')
				comp = 1;
			else {
				dprintf(2, "usage: tr [-cds] SET1 [SET2]\n");
				return 2;
			}
	}
	if (i >= argc || (!del && !squeeze && i + 1 >= argc)) {
		dprintf(2, "usage: tr [-cds] SET1 [SET2]\n");
		return 2;
	}
	n1 = expand(argv[i], s1);
	if (i + 1 < argc)
		n2 = expand(argv[i + 1], s2);
	for (c = 0; c < n1; c++)
		in1[s1[c]] = 1;
	if (comp) {
		n1 = 0;
		for (c = 0; c < 256; c++)
			if (!in1[c])
				s1[n1++] = c;
		memset(in1, 0, sizeof in1);
		for (c = 0; c < n1; c++)
			in1[s1[c]] = 1;
	}
	for (c = 0; c < 256; c++)
		map[c] = c;
	if (!del && n2)
		for (c = 0; c < n1; c++)
			map[s1[c]] = s2[c < n2 ? c : n2 - 1];
	for (c = 0; c < n2; c++)
		in2[s2[c]] = 1;
	for (;;) {
		static unsigned char buf[65536];
		ssize_t r = read(0, buf, sizeof buf), k;
		if (r <= 0)
			break;
		for (k = 0; k < r; k++) {
			int ch = buf[k];
			if (del && in1[ch])
				continue;
			ch = map[ch];
			if (squeeze && ch == last && (del || n2 ? in2[ch] : in1[ch]))
				continue;
			last = ch;
			obuf[olen++] = ch;
			if (olen == sizeof obuf) {
				if (write(1, obuf, olen) < 0)
					return 1;
				olen = 0;
			}
		}
	}
	if (olen && write(1, obuf, olen) < 0)
		return 1;
	return 0;
}
