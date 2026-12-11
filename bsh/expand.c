#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

#define EXP_MAX  65536
#define PATH_LEN 4096

struct state {
	int flags;
	int quoted;
	int meta;
	int err;
	size_t plen;
};

static char ebuf[EXP_MAX];
static size_t eused;
static char pat[EXP_MAX / 4];

static char gpath[PATH_LEN];
static char **gres;
static int gcount, gmax, gerr;

void expand_reset(void)
{
	eused = 0;
}

static void emit(struct state *s, char c, int quoted)
{
	if (eused + 1 >= sizeof ebuf) {
		s->err = 1;
		return;
	}
	ebuf[eused++] = c;
	if (!(s->flags & EXP_GLOB))
		return;
	if (s->plen + 2 >= sizeof pat) {
		s->err = 1;
		return;
	}
	if (c == '*' || c == '?' || c == '[') {
		if (quoted)
			pat[s->plen++] = '\\';
		else
			s->meta = 1;
	} else if (c == '\\') {
		pat[s->plen++] = '\\';
	}
	pat[s->plen++] = c;
}

static void emit_str(struct state *s, const char *v, int quoted)
{
	for (; v && *v; v++)
		emit(s, *v, quoted);
}

static int dollar(struct state *s, const char *p, int dq)
{
	char num[24];
	const char *v = NULL;
	int n, len;

	if (p[1] == '?' || p[1] == '$' || p[1] == '!') {
		if (p[1] == '?')
			snprintf(num, sizeof num, "%d", status);
		else if (p[1] == '$')
			snprintf(num, sizeof num, "%d", getpid());
		else if (last_bg)
			snprintf(num, sizeof num, "%d", last_bg);
		else
			num[0] = 0;
		v = num;
		n = 2;
	} else if (p[1] == '{') {
		len = var_name_len(p + 2);
		if (!len || p[2 + len] != '}') {
			emit(s, '$', dq);
			return 1;
		}
		v = var_get(p + 2, len);
		n = len + 3;
	} else if ((len = var_name_len(p + 1))) {
		v = var_get(p + 1, len);
		n = len + 1;
	} else {
		emit(s, '$', dq);
		return 1;
	}
	emit_str(s, v, dq);
	return n;
}

static int bracket(const char **pp, char c)
{
	const char *q = *pp + 1, *start;
	int neg = 0, ok = 0;
	char lo, hi;

	if (*q == '!' || *q == '^') {
		neg = 1;
		q++;
	}
	start = q;
	while (*q && (*q != ']' || q == start)) {
		lo = *q;
		if (lo == '\\' && q[1])
			lo = *++q;
		hi = lo;
		if (q[1] == '-' && q[2] && q[2] != ']') {
			hi = q[2];
			q += 2;
			if (hi == '\\' && q[1])
				hi = *++q;
		}
		if (c >= lo && c <= hi)
			ok = 1;
		q++;
	}
	if (*q != ']')
		return -1;
	*pp = q;
	return ok != neg;
}

static int one(const char **pp, char c)
{
	const char *p = *pp;
	int r;
	if (!*p)
		return 0;
	if (*p == '?')
		return 1;
	if (*p == '[') {
		r = bracket(pp, c);
		return r >= 0 ? r : c == '[';
	}
	if (*p == '\\' && p[1])
		*pp = ++p;
	return *p == c;
}

int glob_match(const char *p, const char *s)
{
	const char *star = NULL, *resume = NULL;
	while (*s) {
		if (*p == '*') {
			while (*p == '*')
				p++;
			star = p;
			resume = s;
		} else if (one(&p, *s)) {
			p++;
			s++;
		} else if (star) {
			p = star;
			s = ++resume;
		} else {
			return 0;
		}
	}
	while (*p == '*')
		p++;
	return !*p;
}

static int has_meta(const char *p, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++) {
		if (p[i] == '\\')
			i++;
		else if (p[i] == '*' || p[i] == '?' || p[i] == '[')
			return 1;
	}
	return 0;
}

static void add_result(void)
{
	size_t len = strlen(gpath) + 1;
	if (gcount == gmax || eused + len > sizeof ebuf) {
		gerr = 1;
		return;
	}
	gres[gcount++] = memcpy(ebuf + eused, gpath, len);
	eused += len;
}

static void walk(size_t plen, const char *p)
{
	const char *slash = strchr(p, '/');
	size_t clen = slash ? (size_t)(slash - p) : strlen(p), i, nlen;
	char comp[256];
	struct dirent *e;
	struct stat st;
	DIR *d;

	if (!has_meta(p, clen)) {
		for (i = 0; i < clen; i++) {
			if (p[i] == '\\' && i + 1 < clen)
				i++;
			if (plen + 2 >= sizeof gpath)
				return;
			gpath[plen++] = p[i];
		}
		if (slash)
			gpath[plen++] = '/';
		gpath[plen] = 0;
		if (slash)
			walk(plen, slash + 1);
		else if (stat(gpath, &st) == 0 || lstat(gpath, &st) == 0)
			add_result();
		return;
	}
	if (clen >= sizeof comp)
		return;
	memcpy(comp, p, clen);
	comp[clen] = 0;
	d = opendir(plen ? gpath : ".");
	if (!d)
		return;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (e->d_name[0] == '.' && comp[0] != '.')
			continue;
		if (!glob_match(comp, e->d_name))
			continue;
		nlen = strlen(e->d_name);
		if (plen + nlen + 2 > sizeof gpath)
			continue;
		memcpy(gpath + plen, e->d_name, nlen + 1);
		if (slash) {
			gpath[plen + nlen] = '/';
			gpath[plen + nlen + 1] = 0;
			walk(plen + nlen + 1, slash + 1);
		} else {
			add_result();
		}
	}
	closedir(d);
	gpath[plen] = 0;
}

static int glob(const char *p, char **out, int max)
{
	int i, j;
	char *t;

	gres = out;
	gcount = 0;
	gmax = max;
	gerr = 0;
	gpath[0] = 0;
	walk(0, p);
	if (gerr)
		return -1;
	for (i = 1; i < gcount; i++) {
		t = out[i];
		for (j = i; j > 0 && strcmp(out[j - 1], t) > 0; j--)
			out[j] = out[j - 1];
		out[j] = t;
	}
	return gcount;
}

int expand(const char *p, char **out, int max, int flags)
{
	struct state s = { flags, 0, 0, 0, 0 };
	size_t start = eused;
	const char *home;
	int dq = 0, n;

	if (*p == '~' && (p[1] == '/' || !p[1])) {
		home = var_get("HOME", 4);
		emit_str(&s, home ? home : "/", 1);
		p++;
	}
	while (*p) {
		if (*p == '\'' && !dq) {
			for (p++; *p && *p != '\''; p++)
				emit(&s, *p, 1);
			if (*p)
				p++;
			s.quoted = 1;
		} else if (*p == '"') {
			dq = !dq;
			s.quoted = 1;
			p++;
		} else if (*p == '\\') {
			if (dq && !strchr("\"\\$`", p[1])) {
				emit(&s, '\\', 1);
				p++;
			} else if (p[1]) {
				emit(&s, p[1], 1);
				p += 2;
			} else {
				p++;
			}
		} else if (*p == '$') {
			p += dollar(&s, p, dq);
		} else {
			emit(&s, *p++, dq);
		}
	}
	if (s.err || eused >= sizeof ebuf)
		return -1;
	ebuf[eused++] = 0;
	if (!s.quoted && eused - start == 1 && !(flags & EXP_KEEP)) {
		eused = start;
		return 0;
	}
	if (s.meta && (flags & EXP_GLOB)) {
		pat[s.plen] = 0;
		n = glob(pat, out, max);
		if (n != 0)
			return n;
	}
	if (max < 1)
		return -1;
	out[0] = ebuf + start;
	return 1;
}
