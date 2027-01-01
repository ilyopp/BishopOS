#include <stdlib.h>
#include <string.h>
#include "bsh.h"

char *__fmt_fp(long double, char, int, int);
int __fp_neg(long double);

static int parse(const char *s, long double *out)
{
	char *end;
	if (*s == '\'' || *s == '"') {
		*out = (unsigned char)s[1];
		return 0;
	}
	while (*s == ' ' || *s == '\t')
		s++;
	*out = strtold(s, &end);
	return end == s || *end ? -1 : 0;
}

void fmt_float(struct sbuf *o, char conv, const char *flags, int width, int prec, const char *arg, int *err)
{
	long double v = 0;
	char *body, sign = 0;
	int left = strchr(flags, '-') != NULL, zero = strchr(flags, '0') != NULL && !left, n, i;
	size_t len;
	if (arg && *arg && parse(arg, &v) < 0) {
		sherr("printf: %s: invalid number\n", arg);
		*err = 1;
	}
	if (__fp_neg(v))
		sign = '-';
	else if (strchr(flags, '+'))
		sign = '+';
	else if (strchr(flags, ' '))
		sign = ' ';
	if (v != v || v - v != 0)
		zero = 0;
	body = __fmt_fp(v, conv, prec, strchr(flags, '#') != NULL);
	if (!body)
		body = xstrdup("");
	len = strlen(body);
	n = len + (sign != 0);
	if (!left && !zero)
		for (i = n; i < width; i++)
			sb_putc(o, ' ');
	if (sign)
		sb_putc(o, sign);
	if (zero)
		for (i = n; i < width; i++)
			sb_putc(o, '0');
	sb_put(o, body, len);
	if (left)
		for (i = n; i < width; i++)
			sb_putc(o, ' ');
	free(body);
}
