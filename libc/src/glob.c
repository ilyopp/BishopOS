#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int bracket(const char **pp, int c, int flags, int *ok)
{
	const char *p = *pp + 1;
	int neg = 0, hit = 0, first = 1;
	if (*p == '!' || *p == '^') {
		neg = 1;
		p++;
	}
	for (; *p && (first || *p != ']'); first = 0) {
		int lo, hi;
		if (*p == '[' && p[1] == ':') {
			const char *e = strstr(p + 2, ":]");
			if (e) {
				size_t n = e - (p + 2);
				const char *cl = p + 2;
#define CL(name, test) if (n == sizeof name - 1 && !strncmp(cl, name, n) && (test)) hit = 1
				CL("alpha", (c | 32) >= 'a' && (c | 32) <= 'z');
				CL("digit", c >= '0' && c <= '9');
				CL("alnum", ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9'));
				CL("upper", c >= 'A' && c <= 'Z');
				CL("lower", c >= 'a' && c <= 'z');
				CL("space", c == ' ' || (c >= '\t' && c <= '\r'));
				CL("blank", c == ' ' || c == '\t');
				CL("punct", c > 32 && c < 127 && !(((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9')));
				CL("xdigit", (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'));
				CL("print", c >= 32 && c < 127);
				CL("graph", c > 32 && c < 127);
				CL("cntrl", c < 32 || c == 127);
#undef CL
				p = e + 2;
				continue;
			}
		}
		if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1])
			p++;
		lo = (unsigned char)*p++;
		hi = lo;
		if (*p == '-' && p[1] && p[1] != ']') {
			p++;
			if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1])
				p++;
			hi = (unsigned char)*p++;
		}
		if (c >= lo && c <= hi)
			hit = 1;
	}
	if (*p != ']')
		return 0;
	*pp = p;
	*ok = hit != neg;
	return 1;
}

int fnmatch(const char *p, const char *s, int flags)
{
	const char *sp = NULL, *ss = NULL, *start = s;
	int ok;
	for (;;) {
		if (*s && *s == '.' && (flags & FNM_PERIOD) &&
		    (s == start || ((flags & FNM_PATHNAME) && s[-1] == '/')) && *p != '.') {
			if (*p == '*' || *p == '?' || *p == '[')
				goto fail;
		}
		if (*p == '*') {
			while (*p == '*')
				p++;
			sp = p;
			ss = s;
			continue;
		}
		if (!*s) {
			if (!*p)
				return 0;
			goto fail;
		}
		if (*p == '?' && !((flags & FNM_PATHNAME) && *s == '/')) {
			p++;
			s++;
			continue;
		}
		if (*p == '[' && !((flags & FNM_PATHNAME) && *s == '/')) {
			const char *q = p;
			if (bracket(&q, (unsigned char)*s, flags, &ok)) {
				if (!ok)
					goto fail;
				p = q + 1;
				s++;
				continue;
			}
		}
		if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1])
			p++;
		if (*p && *p == *s) {
			p++;
			s++;
			continue;
		}
	fail:
		if (!sp || !ss || !*ss || ((flags & FNM_PATHNAME) && *ss == '/'))
			return FNM_NOMATCH;
		p = sp;
		s = ++ss;
	}
}

struct res {
	char **v;
	size_t n, cap;
	int err;
};

static int add(struct res *r, const char *s, int mark)
{
	struct stat st;
	size_t len = strlen(s);
	char *c;
	if (r->n + 2 > r->cap) {
		size_t nc = r->cap ? r->cap * 2 : 16;
		char **nv = realloc(r->v, nc * sizeof *nv);
		if (!nv)
			return -1;
		r->v = nv;
		r->cap = nc;
	}
	mark = mark && stat(s, &st) == 0 && S_ISDIR(st.st_mode) && len && s[len - 1] != '/';
	c = malloc(len + 2);
	if (!c)
		return -1;
	memcpy(c, s, len);
	if (mark)
		c[len++] = '/';
	c[len] = 0;
	r->v[r->n++] = c;
	return 0;
}

static int magic(const char *s, size_t n, int flags)
{
	size_t i;
	for (i = 0; i < n; i++) {
		if (s[i] == '*' || s[i] == '?' || s[i] == '[')
			return 1;
		if (s[i] == '\\' && !(flags & GLOB_NOESCAPE) && i + 1 < n)
			i++;
	}
	return 0;
}

static void unescape(char *d, const char *s, size_t n, int flags)
{
	size_t i;
	for (i = 0; i < n; i++) {
		if (s[i] == '\\' && !(flags & GLOB_NOESCAPE) && i + 1 < n)
			i++;
		*d++ = s[i];
	}
	*d = 0;
}

static int walk(char *path, size_t plen, const char *pat, int flags, int (*errf)(const char *, int), struct res *r)
{
	const char *end;
	size_t n;
	struct stat st;
	while (*pat == '/') {
		if (plen < 4094)
			path[plen++] = '/';
		pat++;
	}
	path[plen] = 0;
	if (!*pat) {
		if (plen && lstat(path, &st) == 0 && add(r, path, flags & GLOB_MARK) < 0)
			return GLOB_NOSPACE;
		return 0;
	}
	end = strchr(pat, '/');
	n = end ? (size_t)(end - pat) : strlen(pat);
	if (plen + n + 2 > 4096)
		return 0;
	if (!magic(pat, n, flags)) {
		unescape(path + plen, pat, n, flags);
		return walk(path, plen + strlen(path + plen), pat + n, flags, errf, r);
	} else {
		char comp[256];
		DIR *d;
		struct dirent *e;
		int ret = 0;
		if (n >= sizeof comp)
			return 0;
		memcpy(comp, pat, n);
		comp[n] = 0;
		d = opendir(plen ? path : ".");
		if (!d) {
			if (errno != ENOENT && errno != ENOTDIR && ((errf && errf(plen ? path : ".", errno)) || (flags & GLOB_ERR)))
				return GLOB_ABORTED;
			return 0;
		}
		while ((e = readdir(d))) {
			size_t l = strlen(e->d_name);
			if (fnmatch(comp, e->d_name, FNM_PERIOD | (flags & GLOB_NOESCAPE ? FNM_NOESCAPE : 0)))
				continue;
			if (plen + l + 2 > 4096)
				continue;
			memcpy(path + plen, e->d_name, l + 1);
			ret = walk(path, plen + l, pat + n, flags, errf, r);
			if (ret)
				break;
		}
		closedir(d);
		return ret;
	}
}

static int cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int glob(const char *pat, int flags, int (*errf)(const char *, int), glob_t *g)
{
	struct res r = { 0 };
	char path[4096];
	size_t i, offs = flags & GLOB_DOOFFS ? g->gl_offs : 0, old = 0;
	int ret;
	if (!(flags & GLOB_DOOFFS))
		g->gl_offs = 0;
	ret = walk(path, 0, pat, flags, errf, &r);
	if (!ret && !r.n && (flags & GLOB_NOCHECK) && add(&r, pat, 0) < 0)
		ret = GLOB_NOSPACE;
	if (ret || !r.n) {
		for (i = 0; i < r.n; i++)
			free(r.v[i]);
		free(r.v);
		if (!(flags & GLOB_APPEND)) {
			g->gl_pathc = 0;
			g->gl_pathv = NULL;
		}
		return ret ? ret : GLOB_NOMATCH;
	}
	if (!(flags & GLOB_NOSORT))
		qsort(r.v, r.n, sizeof *r.v, cmp);
	if (flags & GLOB_APPEND && g->gl_pathv)
		old = g->gl_pathc;
	else
		g->gl_pathv = NULL;
	{
		char **nv = realloc(g->gl_pathv, (offs + old + r.n + 1) * sizeof *nv);
		if (!nv) {
			for (i = 0; i < r.n; i++)
				free(r.v[i]);
			free(r.v);
			return GLOB_NOSPACE;
		}
		if (!old)
			for (i = 0; i < offs; i++)
				nv[i] = NULL;
		memcpy(nv + offs + old, r.v, r.n * sizeof *nv);
		nv[offs + old + r.n] = NULL;
		g->gl_pathv = nv;
		g->gl_pathc = old + r.n;
	}
	free(r.v);
	return ret;
}

void globfree(glob_t *g)
{
	size_t i;
	if (!g->gl_pathv)
		return;
	for (i = 0; i < g->gl_pathc; i++)
		free(g->gl_pathv[g->gl_offs + i]);
	free(g->gl_pathv);
	g->gl_pathv = NULL;
	g->gl_pathc = 0;
}
