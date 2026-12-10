#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void exit(int code)
{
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
