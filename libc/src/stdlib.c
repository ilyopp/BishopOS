#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const char *__progname;

void exit(int code)
{
	if (fflush(NULL) && !code) {
		dprintf(2, "%s: write error: %s\n", __progname, strerror(errno));
		code = 1;
	}
	_exit(code);
}

int atoi(const char *s)
{
	int n = 0, neg = 0;
	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == '-' || *s == '+')
		neg = *s++ == '-';
	while (*s >= '0' && *s <= '9')
		n = n * 10 + *s++ - '0';
	return neg ? -n : n;
}

char *getenv(const char *name)
{
	size_t len = strlen(name);
	char **e;
	if (!environ)
		return NULL;
	for (e = environ; *e; e++)
		if (!strncmp(*e, name, len) && (*e)[len] == '=')
			return *e + len + 1;
	return NULL;
}

unsigned long strtoul(const char *s, char **end, int base)
{
	const char *start = s;
	unsigned long n = 0;
	int neg = 0, any = 0, d;
	while (*s == ' ' || (*s >= '\t' && *s <= '\r'))
		s++;
	if (*s == '-' || *s == '+')
		neg = *s++ == '-';
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') &&
	    ((s[2] >= '0' && s[2] <= '9') || ((s[2] | 32) >= 'a' && (s[2] | 32) <= 'f'))) {
		s += 2;
		base = 16;
	} else if (base == 0)
		base = *s == '0' ? 8 : 10;
	for (;; s++) {
		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (*s >= 'a' && *s <= 'z')
			d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'Z')
			d = *s - 'A' + 10;
		else
			break;
		if (d >= base)
			break;
		n = n * base + d;
		any = 1;
	}
	if (end)
		*end = (char *)(any ? s : start);
	return neg ? -n : n;
}

long strtol(const char *s, char **end, int base)
{
	return (long)strtoul(s, end, base);
}

static void swap(char *a, char *b, size_t size)
{
	char t;
	while (size--) {
		t = *a;
		*a++ = *b;
		*b++ = t;
	}
}

static void merge(char *base, char *tmp, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	size_t h = n / 2, i = 0, j = h, k = 0;
	if (n < 2)
		return;
	if (n == 2) {
		if (cmp(base, base + size) > 0)
			swap(base, base + size, size);
		return;
	}
	merge(base, tmp, h, size, cmp);
	merge(base + h * size, tmp, n - h, size, cmp);
	while (i < h && j < n) {
		if (cmp(base + j * size, base + i * size) < 0)
			memcpy(tmp + k++ * size, base + j++ * size, size);
		else
			memcpy(tmp + k++ * size, base + i++ * size, size);
	}
	while (i < h)
		memcpy(tmp + k++ * size, base + i++ * size, size);
	memcpy(base, tmp, k * size);
}

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	char *tmp;
	size_t i, j;
	if (n < 2)
		return;
	tmp = malloc(n * size);
	if (tmp) {
		merge(base, tmp, n, size, cmp);
		free(tmp);
		return;
	}
	for (i = 1; i < n; i++)
		for (j = i; j > 0 && cmp((char *)base + (j - 1) * size, (char *)base + j * size) > 0; j--)
			swap((char *)base + (j - 1) * size, (char *)base + j * size, size);
}
