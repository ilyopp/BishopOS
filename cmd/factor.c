#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int factor(const char *s)
{
	char *end;
	unsigned long long n = strtoull(s, &end, 10), p;
	if (end == s || *end || *s == '-') {
		fprintf(stderr, "factor: '%s' is not a valid positive integer\n", s);
		return 1;
	}
	printf("%llu:", n);
	for (p = 2; p <= n / p; p += p == 2 ? 1 : 2)
		while (n % p == 0) {
			printf(" %llu", p);
			n /= p;
		}
	if (n > 1)
		printf(" %llu", n);
	putchar('\n');
	return 0;
}

int main(int argc, char **argv)
{
	int i, status = 0;
	char *line = NULL, *tok, *save;
	size_t cap = 0;
	if (argc > 1) {
		for (i = 1; i < argc; i++)
			status |= factor(argv[i]);
		return status;
	}
	while (getline(&line, &cap, stdin) > 0)
		for (tok = strtok_r(line, " \t\n", &save); tok; tok = strtok_r(NULL, " \t\n", &save))
			status |= factor(tok);
	free(line);
	return status;
}
