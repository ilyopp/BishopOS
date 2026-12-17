#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "source.h"

static int order(int c)
{
	if (isdigit(c))
		return 0;
	if (isalpha(c))
		return c;
	if (c == '~')
		return -1;
	return c ? c + 256 : 0;
}

static int deb_part(const char *a, const char *b)
{
	while (*a || *b) {
		int diff = 0;
		while ((*a && !isdigit((unsigned char)*a)) || (*b && !isdigit((unsigned char)*b))) {
			int ac = order((unsigned char)*a), bc = order((unsigned char)*b);
			if (ac != bc)
				return ac < bc ? -1 : 1;
			a++, b++;
		}
		while (*a == '0')
			a++;
		while (*b == '0')
			b++;
		while (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
			if (!diff)
				diff = *a - *b;
			a++, b++;
		}
		if (isdigit((unsigned char)*a))
			return 1;
		if (isdigit((unsigned char)*b))
			return -1;
		if (diff)
			return diff < 0 ? -1 : 1;
	}
	return 0;
}

static void split_evr(const char *v, long *epoch, char **ver, char **rev)
{
	const char *colon = strchr(v, ':'), *dash;
	*epoch = 0;
	if (colon) {
		*epoch = strtol(v, NULL, 10);
		v = colon + 1;
	}
	dash = strrchr(v, '-');
	*ver = dash ? fmt("%.*s", (int)(dash - v), v) : xstrdup(v);
	*rev = dash ? xstrdup(dash + 1) : NULL;
}

static int deb_vercmp(const char *a, const char *b)
{
	long ea, eb;
	char *va, *ra, *vb, *rb;
	int r;
	split_evr(a, &ea, &va, &ra);
	split_evr(b, &eb, &vb, &rb);
	r = ea != eb ? (ea < eb ? -1 : 1) : deb_part(va, vb);
	if (!r)
		r = deb_part(ra ? ra : "", rb ? rb : "");
	free(va);
	free(ra);
	free(vb);
	free(rb);
	return r;
}

static int rpm_part(const char *a, const char *b)
{
	const char *one = a, *two = b, *p1, *p2;
	if (!strcmp(a, b))
		return 0;
	while (*one && *two) {
		int isnum, rc;
		size_t l1, l2;
		p1 = one, p2 = two;
		while (*one && !isalnum((unsigned char)*one))
			one++;
		while (*two && !isalnum((unsigned char)*two))
			two++;
		if (!*one || !*two)
			break;
		if (one - p1 != two - p2)
			return one - p1 < two - p2 ? -1 : 1;
		p1 = one, p2 = two;
		isnum = isdigit((unsigned char)*p1);
		if (isnum) {
			while (isdigit((unsigned char)*p1))
				p1++;
			while (isdigit((unsigned char)*p2))
				p2++;
		} else {
			while (isalpha((unsigned char)*p1))
				p1++;
			while (isalpha((unsigned char)*p2))
				p2++;
		}
		if (two == p2)
			return isnum ? 1 : -1;
		if (isnum) {
			while (*one == '0' && one < p1 - 1)
				one++;
			while (*two == '0' && two < p2 - 1)
				two++;
			if (p1 - one != p2 - two)
				return p1 - one > p2 - two ? 1 : -1;
		}
		l1 = p1 - one, l2 = p2 - two;
		rc = strncmp(one, two, l1 < l2 ? l1 : l2);
		if (!rc && l1 != l2)
			rc = l1 < l2 ? -1 : 1;
		if (rc)
			return rc < 0 ? -1 : 1;
		one = p1, two = p2;
	}
	if (!*one && !*two)
		return 0;
	return (!*one && !isalpha((unsigned char)*two)) || isalpha((unsigned char)*one) ? -1 : 1;
}

static void arch_evr(const char *v, char **epoch, char **ver, char **rel)
{
	const char *s = v, *dash;
	while (isdigit((unsigned char)*s))
		s++;
	dash = strrchr(s, '-');
	if (*s == ':') {
		*epoch = s == v ? xstrdup("0") : fmt("%.*s", (int)(s - v), v);
		v = s + 1;
	} else
		*epoch = xstrdup("0");
	*ver = dash && dash >= v ? fmt("%.*s", (int)(dash - v), v) : xstrdup(v);
	*rel = dash && dash >= v ? xstrdup(dash + 1) : NULL;
}

static int arch_vercmp(const char *a, const char *b)
{
	char *ea, *va, *ra, *eb, *vb, *rb;
	int r;
	if (!strcmp(a, b))
		return 0;
	arch_evr(a, &ea, &va, &ra);
	arch_evr(b, &eb, &vb, &rb);
	r = rpm_part(ea, eb);
	if (!r)
		r = rpm_part(va, vb);
	if (!r && ra && rb)
		r = rpm_part(ra, rb);
	free(ea);
	free(va);
	free(ra);
	free(eb);
	free(vb);
	free(rb);
	return r;
}

enum { T_INVALID = -1, T_DIGIT_OR_ZERO, T_DIGIT, T_LETTER, T_SUFFIX, T_SUFFIX_NO, T_REVISION_NO, T_END };

static void apk_next(int *type, const char **s)
{
	int n = T_INVALID;
	const char *p = *s;
	if (!*p)
		n = T_END;
	else if ((*type == T_DIGIT || *type == T_DIGIT_OR_ZERO) && islower((unsigned char)*p))
		n = T_LETTER;
	else if (*type == T_LETTER && isdigit((unsigned char)*p))
		n = T_DIGIT;
	else if (*type == T_SUFFIX && isdigit((unsigned char)*p))
		n = T_SUFFIX_NO;
	else if (*p == '.')
		n = T_DIGIT_OR_ZERO, p++;
	else if (*p == '_')
		n = T_SUFFIX, p++;
	else if (*p == '-' && p[1] == 'r')
		n = T_REVISION_NO, p += 2;
	if (n < *type && !((n == T_DIGIT_OR_ZERO && *type == T_DIGIT) || (n == T_SUFFIX && *type == T_SUFFIX_NO) ||
			   (n == T_DIGIT && *type == T_LETTER)))
		n = T_INVALID;
	*type = n;
	*s = p;
}

static long apk_token(int *type, const char **s)
{
	static const char *const pre[] = { "alpha", "beta", "pre", "rc" }, *const post[] = { "cvs", "svn", "git", "hg",
											  "p" };
	const char *p = *s;
	long v = 0;
	int i, nt = T_INVALID;
	if (!*p) {
		*type = T_END;
		return 0;
	}
	switch (*type) {
	case T_DIGIT_OR_ZERO:
		if (*p == '0') {
			for (i = 0; p[i] == '0'; i++)
				;
			*s = p + i;
			*type = T_DIGIT;
			return -i;
		}
		__attribute__((fallthrough));
	case T_DIGIT:
	case T_SUFFIX_NO:
	case T_REVISION_NO:
		for (; isdigit((unsigned char)*p); p++)
			v = v * 10 + (*p - '0');
		break;
	case T_LETTER:
		v = *p++;
		break;
	case T_SUFFIX:
		for (i = 0; i < 4; i++)
			if (!strncmp(p, pre[i], strlen(pre[i])))
				break;
		if (i < 4) {
			p += strlen(pre[i]);
			v = i - 4;
			break;
		}
		for (i = 0; i < 5; i++)
			if (!strncmp(p, post[i], strlen(post[i])))
				break;
		if (i < 5) {
			p += strlen(post[i]);
			v = i;
			break;
		}
		__attribute__((fallthrough));
	default:
		*type = T_INVALID;
		return -1;
	}
	*s = p;
	nt = *type;
	apk_next(&nt, s);
	*type = nt;
	return v;
}

static int apk_vercmp(const char *a, const char *b)
{
	int at = T_DIGIT, bt = T_DIGIT;
	long av = 0, bv = 0;
	while (at == bt && at != T_END && at != T_INVALID && av == bv) {
		av = apk_token(&at, &a);
		bv = apk_token(&bt, &b);
	}
	if (av != bv)
		return av < bv ? -1 : 1;
	if (at == bt)
		return 0;
	if (at == T_SUFFIX && apk_token(&at, &a) < 0)
		return -1;
	if (bt == T_SUFFIX && apk_token(&bt, &b) < 0)
		return 1;
	if (at != bt)
		return at > bt ? -1 : 1;
	return 0;
}

int vercmp_type(const char *type, const char *a, const char *b)
{
	if (!strcmp(type, "deb"))
		return deb_vercmp(a, b);
	if (!strcmp(type, "arch"))
		return arch_vercmp(a, b);
	return apk_vercmp(a, b);
}

int cmd_vercmp(int argc, char **argv)
{
	if (argc != 3 || (strcmp(argv[0], "deb") && strcmp(argv[0], "arch") && strcmp(argv[0], "apk")))
		die("usage: bpk vercmp deb|arch|apk VERSION VERSION");
	printf("%d\n", vercmp_type(argv[0], argv[1], argv[2]));
	return 0;
}
