#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "source.h"

struct prov {
	char *name, *ver;
	long pkg, next;
};

struct table {
	struct fpkg *v;
	size_t n, cap, npv;
	long *head, *next, *phead;
	struct prov *pv;
};

struct atom {
	char name[256], op[3], ver[256];
};

static const char *type;
static struct table av, in;
static char *planned;
long *solve_asked;
size_t nsolve_asked;
static long *path;
static size_t npath;
static long *order;
static size_t norder;
static struct buf why;

static unsigned long hstr(const char *s)
{
	unsigned long h = 5381;
	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return h;
}

static void parse_atom(const char *s, size_t len, struct atom *a)
{
	size_t i = 0, k;
	memset(a, 0, sizeof *a);
	for (k = 0; i < len && !strchr("<>=~", s[i]) && k < sizeof a->name - 1; i++)
		a->name[k++] = s[i];
	for (k = 0; i < len && strchr("<>=~", s[i]) && k < 2; i++)
		a->op[k++] = s[i];
	for (k = 0; i < len && k < sizeof a->ver - 1; i++)
		a->ver[k++] = s[i];
}

static void build(struct table *t, struct fpkg *v, size_t n)
{
	size_t i;
	memset(t, 0, sizeof *t);
	t->v = v;
	t->n = n;
	for (t->cap = 64; t->cap < 2 * n; t->cap *= 2)
		;
	t->head = xmalloc(t->cap * sizeof(long));
	t->phead = xmalloc(t->cap * sizeof(long));
	t->next = xmalloc((n + 1) * sizeof(long));
	for (i = 0; i < t->cap; i++)
		t->head[i] = t->phead[i] = -1;
	for (i = 0; i < n; i++) {
		unsigned long h = hstr(v[i].f[F_NAME]) & (t->cap - 1);
		char *list = v[i].f[F_PROVIDES], *tok, *end;
		t->next[i] = t->head[h];
		t->head[h] = i;
		for (tok = list; tok && *tok; tok = end) {
			struct atom a;
			while (*tok == ' ')
				tok++;
			for (end = tok; *end && *end != ' '; end++)
				;
			if (end == tok)
				break;
			parse_atom(tok, end - tok, &a);
			if (!(t->npv & (t->npv + 1)) || !t->npv)
				t->pv = xrealloc(t->pv, (2 * t->npv + 2) * sizeof *t->pv);
			t->pv[t->npv].name = xstrdup(a.name);
			t->pv[t->npv].ver = *a.op ? xstrdup(a.ver) : NULL;
			t->pv[t->npv].pkg = i;
			h = hstr(a.name) & (t->cap - 1);
			t->pv[t->npv].next = t->phead[h];
			t->phead[h] = t->npv++;
		}
	}
}

static void destroy(struct table *t)
{
	size_t i;
	for (i = 0; i < t->npv; i++) {
		free(t->pv[i].name);
		free(t->pv[i].ver);
	}
	free(t->pv);
	free(t->head);
	free(t->next);
	free(t->phead);
}

static int ver_ok(const char *have, const struct atom *a)
{
	int c;
	if (!*a->op)
		return 1;
	if (!have)
		return 0;
	if (!strcmp(a->op, "~") || !strcmp(a->op, "=~"))
		return !strncmp(have, a->ver, strlen(a->ver));
	c = vercmp_type(type, have, a->ver);
	if (!strcmp(a->op, "=") || !strcmp(a->op, "=="))
		return c == 0;
	if (!strcmp(a->op, "<"))
		return c < 0;
	if (!strcmp(a->op, "<="))
		return c <= 0;
	if (!strcmp(a->op, ">"))
		return c > 0;
	if (!strcmp(a->op, ">="))
		return c >= 0;
	return 0;
}

static int newer(const struct table *t, long a, long b)
{
	return b < 0 || vercmp_type(type, t->v[a].f[F_VERSION], t->v[b].f[F_VERSION]) > 0;
}

static long find(const struct table *t, const struct atom *a, const char *mask)
{
	unsigned long h = hstr(a->name) & (t->cap - 1);
	long i, best = -1;
	for (i = t->head[h]; i >= 0; i = t->next[i])
		if (!strcmp(t->v[i].f[F_NAME], a->name) && ver_ok(t->v[i].f[F_VERSION], a) && (!mask || mask[i]) &&
		    newer(t, i, best))
			best = i;
	if (best >= 0)
		return best;
	for (i = t->phead[h]; i >= 0; i = t->pv[i].next) {
		struct prov *p = &t->pv[i];
		if (!strcmp(p->name, a->name) && ver_ok(p->ver, a) && (!mask || mask[p->pkg]) &&
		    (best < 0 || (!mask && newer(t, p->pkg, best))))
			best = p->pkg;
	}
	return best;
}

static long installed_named(const char *name)
{
	unsigned long h = hstr(name) & (in.cap - 1);
	long i;
	for (i = in.head[h]; i >= 0; i = in.next[i])
		if (!strcmp(in.v[i].f[F_NAME], name))
			return i;
	return -1;
}

static long planned_named(const char *name)
{
	unsigned long h = hstr(name) & (av.cap - 1);
	long i;
	for (i = av.head[h]; i >= 0; i = av.next[i])
		if (planned[i] && !strcmp(av.v[i].f[F_NAME], name))
			return i;
	return -1;
}

static int satisfied(const struct atom *a)
{
	long i;
	if (find(&av, a, planned) >= 0)
		return 1;
	i = find(&in, a, NULL);
	return i >= 0 && planned_named(in.v[i].f[F_NAME]) < 0;
}

static int pkg_matches(const struct fpkg *p, const struct atom *a)
{
	const char *tok, *end;
	if (!strcmp(p->f[F_NAME], a->name))
		return ver_ok(p->f[F_VERSION], a);
	for (tok = p->f[F_PROVIDES]; tok && *tok; tok = end) {
		struct atom pa;
		while (*tok == ' ')
			tok++;
		for (end = tok; *end && *end != ' '; end++)
			;
		if (end == tok)
			break;
		parse_atom(tok, end - tok, &pa);
		if (!strcmp(pa.name, a->name) && ver_ok(*pa.op ? pa.ver : NULL, a))
			return 1;
	}
	return 0;
}

static int conflicts_with(const struct fpkg *x, const struct fpkg *y)
{
	const char *tok, *end;
	for (tok = x->f[F_CONFLICTS]; tok && *tok; tok = end) {
		struct atom a;
		while (*tok == ' ')
			tok++;
		for (end = tok; *end && *end != ' '; end++)
			;
		if (end == tok)
			break;
		parse_atom(tok, end - tok, &a);
		if (strcmp(a.name, x->f[F_NAME]) && pkg_matches(y, &a))
			return 1;
	}
	return 0;
}

static const char *conflict(long idx)
{
	const struct fpkg *x = &av.v[idx];
	size_t k;
	for (k = 0; k < norder + npath; k++) {
		const struct fpkg *y = &av.v[k < norder ? order[k] : path[k - norder]];
		if (strcmp(y->f[F_NAME], x->f[F_NAME]) && (conflicts_with(x, y) || conflicts_with(y, x)))
			return y->f[F_NAME];
	}
	for (k = 0; k < in.n; k++) {
		const struct fpkg *y = &in.v[k];
		if (strcmp(y->f[F_NAME], x->f[F_NAME]) && planned_named(y->f[F_NAME]) < 0 &&
		    (conflicts_with(x, y) || conflicts_with(y, x)))
			return y->f[F_NAME];
	}
	return NULL;
}

static int visit(long idx, int depth);
static char **held_names;
static int nheld_names;

static int group(long idx, const char *g, size_t glen, int depth)
{
	const char *alt = g, *end = g + glen, *bar;
	struct atom a;
	for (alt = g; alt < end; alt = bar + 1) {
		bar = memchr(alt, '|', end - alt);
		if (!bar)
			bar = end;
		parse_atom(alt, bar - alt, &a);
		if (satisfied(&a))
			return 0;
		if (bar == end)
			break;
	}
	why.len = 0;
	for (alt = g; alt < end; alt = bar + 1) {
		long cand;
		bar = memchr(alt, '|', end - alt);
		if (!bar)
			bar = end;
		parse_atom(alt, bar - alt, &a);
		cand = find(&av, &a, NULL);
		if (cand >= 0 && !visit(cand, depth + 1))
			return 0;
		if (bar == end)
			break;
	}
	if (!why.len)
		bprintf(&why, "%s %s needs %.*s, which nothing in the source can give", av.v[idx].f[F_NAME],
		av.v[idx].f[F_VERSION], (int)glen, g);
	return -1;
}

static int visit(long idx, int depth)
{
	size_t saved = norder;
	const char *c, *g, *e;
	long same;
	if (planned[idx])
		return 0;
	if ((same = planned_named(av.v[idx].f[F_NAME])) >= 0) {
		why.len = 0;
		bprintf(&why, "%s is needed in two versions (%s and %s)", av.v[idx].f[F_NAME], av.v[same].f[F_VERSION],
			av.v[idx].f[F_VERSION]);
		return -1;
	}
	if (depth > 2000)
		die("dependency chain too deep at %s", av.v[idx].f[F_NAME]);
	if (!force && has_word(held_names, nheld_names, av.v[idx].f[F_NAME]) &&
	    (same = installed_named(av.v[idx].f[F_NAME])) >= 0 &&
	    strcmp(in.v[same].f[F_VERSION], av.v[idx].f[F_VERSION])) {
		why.len = 0;
		bprintf(&why, "%s is held at %s (use -f to change it)", av.v[idx].f[F_NAME], in.v[same].f[F_VERSION]);
		return -1;
	}
	if ((c = conflict(idx))) {
		why.len = 0;
		bprintf(&why, "%s %s conflicts with %s", av.v[idx].f[F_NAME], av.v[idx].f[F_VERSION], c);
		return -1;
	}
	planned[idx] = 1;
	path = xrealloc(path, (npath + 1) * sizeof *path);
	path[npath++] = idx;
	for (g = nodeps ? NULL : av.v[idx].f[F_DEPENDS]; g && *g; g = e) {
		while (*g == ' ')
			g++;
		for (e = g; *e && *e != ' '; e++)
			;
		if (e == g)
			break;
		if (group(idx, g, e - g, depth)) {
			size_t k;
			for (k = saved; k < norder; k++)
				planned[order[k]] = 0;
			norder = saved;
			planned[idx] = 0;
			npath--;
			return -1;
		}
	}
	npath--;
	order = xrealloc(order, (norder + 1) * sizeof *order);
	order[norder++] = idx;
	return 0;
}

static int wanted_by_install_if(long idx)
{
	const char *tok = av.v[idx].f[F_EXTRA], *end;
	struct atom a;
	int real = 0;
	if (!tok || !*tok)
		return 0;
	for (; *tok; tok = end) {
		while (*tok == ' ')
			tok++;
		for (end = tok; *end && *end != ' '; end++)
			;
		if (end == tok)
			break;
		parse_atom(tok, end - tok, &a);
		if (strcmp(a.name, "openrc") && !satisfied(&a))
			return 0;
		real |= strcmp(a.name, "openrc") != 0;
	}
	return real;
}

static void install_if(void)
{
	int more = 1;
	size_t k;
	while (more) {
		more = 0;
		for (k = 0; k < av.n; k++) {
			struct atom a;
			if (planned[k] || installed_named(av.v[k].f[F_NAME]) >= 0 || !wanted_by_install_if(k))
				continue;
			memset(&a, 0, sizeof a);
			snprintf(a.name, sizeof a.name, "%s", av.v[k].f[F_NAME]);
			if (find(&av, &a, NULL) == (long)k && !visit(k, 0))
				more = 1;
		}
	}
}

long *solve(const char *t, struct fpkg *avail, size_t navail, struct fpkg *inst, size_t ninst, char **names,
	    int nnames, int upgrade, char **hold, int nhold, size_t *count)
{
	long *out;
	size_t k, n = 0;
	int i;
	type = t;
	build(&av, avail, navail);
	build(&in, inst, ninst);
	planned = calloc(navail + 1, 1);
	if (!planned)
		die("out of memory");
	order = NULL;
	norder = 0;
	nsolve_asked = 0;
	held_names = hold;
	nheld_names = nhold;
	for (i = 0; i < nnames; i++) {
		struct atom a;
		long idx, cur;
		parse_atom(names[i], strlen(names[i]), &a);
		if ((idx = find(&av, &a, NULL)) < 0)
			die("%s: no such package in this source", names[i]);
		solve_asked = xrealloc(solve_asked, (nsolve_asked + 1) * sizeof *solve_asked);
		solve_asked[nsolve_asked++] = idx;
		cur = installed_named(av.v[idx].f[F_NAME]);
		if (cur >= 0 && !strcmp(in.v[cur].f[F_VERSION], av.v[idx].f[F_VERSION]) && !force) {
			printf("%s %s is already installed\n", av.v[idx].f[F_NAME], av.v[idx].f[F_VERSION]);
			continue;
		}
		if (visit(idx, 0))
			die("cannot install %s: %s", names[i], why.s);
	}
	for (k = 0; upgrade && k < in.n; k++) {
		struct atom a;
		long idx;
		if (has_word(hold, nhold, in.v[k].f[F_NAME]))
			continue;
		memset(&a, 0, sizeof a);
		snprintf(a.name, sizeof a.name, "%s", in.v[k].f[F_NAME]);
		idx = find(&av, &a, NULL);
		if (idx >= 0 && strcmp(av.v[idx].f[F_NAME], in.v[k].f[F_NAME]))
			continue;
		if (idx >= 0 && vercmp_type(type, av.v[idx].f[F_VERSION], in.v[k].f[F_VERSION]) > 0 && visit(idx, 0))
			die("cannot upgrade %s: %s", in.v[k].f[F_NAME], why.s);
	}
	if (!strcmp(type, "apk") && !nodeps)
		install_if();
	out = xmalloc((norder + 1) * sizeof *out);
	for (k = 0; k < norder; k++) {
		long cur = installed_named(av.v[order[k]].f[F_NAME]);
		if (cur >= 0 && !strcmp(in.v[cur].f[F_VERSION], av.v[order[k]].f[F_VERSION]) && !force)
			continue;
		out[n++] = order[k];
	}
	*count = n;
	free(order);
	free(planned);
	free(path);
	path = NULL;
	npath = 0;
	destroy(&av);
	destroy(&in);
	return out;
}

static int group_met(const char *g, size_t glen, struct fpkg *inst, size_t n, char **gone, int ngone)
{
	const char *alt, *end = g + glen, *bar;
	size_t k;
	for (alt = g; alt < end; alt = bar + 1) {
		struct atom a;
		bar = memchr(alt, '|', end - alt);
		if (!bar)
			bar = end;
		parse_atom(alt, bar - alt, &a);
		for (k = 0; k < n; k++)
			if (!has_word(gone, ngone, inst[k].f[F_NAME]) && pkg_matches(&inst[k], &a))
				return 1;
		if (bar == end)
			break;
	}
	return 0;
}

const char *still_needed(const char *t, struct fpkg *inst, size_t n, char **gone, int ngone)
{
	size_t k;
	type = t;
	for (k = 0; k < n; k++) {
		const char *g, *e;
		if (has_word(gone, ngone, inst[k].f[F_NAME]))
			continue;
		for (g = inst[k].f[F_DEPENDS]; g && *g; g = e) {
			while (*g == ' ')
				g++;
			for (e = g; *e && *e != ' '; e++)
				;
			if (e == g)
				break;
			if (group_met(g, e - g, inst, n, NULL, 0) && !group_met(g, e - g, inst, n, gone, ngone))
				return inst[k].f[F_NAME];
		}
	}
	return NULL;
}

void keep_needed(const char *t, struct fpkg *inst, size_t n, char *keep)
{
	int changed = 1;
	type = t;
	while (changed) {
		size_t k;
		changed = 0;
		for (k = 0; k < n; k++) {
			const char *g, *e;
			if (!keep[k])
				continue;
			for (g = inst[k].f[F_DEPENDS]; g && *g; g = e) {
				const char *alt, *bar;
				long first = -1;
				int met = 0;
				while (*g == ' ')
					g++;
				for (e = g; *e && *e != ' '; e++)
					;
				if (e == g)
					break;
				for (alt = g; alt < e && !met; alt = bar + 1) {
					struct atom a;
					size_t j;
					bar = memchr(alt, '|', e - alt);
					if (!bar)
						bar = e;
					parse_atom(alt, bar - alt, &a);
					for (j = 0; j < n && !met; j++)
						if (!strcmp(inst[j].f[F_NAME], a.name) && pkg_matches(&inst[j], &a)) {
							if (!keep[j])
								keep[j] = changed = 1;
							met = 1;
						}
					for (j = 0; j < n && !met; j++)
						if (pkg_matches(&inst[j], &a)) {
							if (keep[j])
								met = 1;
							else if (first < 0)
								first = j;
						}
					if (bar == e)
						break;
				}
				if (!met && first >= 0) {
					keep[first] = 1;
					changed = 1;
				}
			}
		}
	}
}
