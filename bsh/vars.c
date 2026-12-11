#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bsh.h"

struct elem {
	long idx;
	char *key;
	char *val;
};

struct var {
	char *name;
	char *value;
	char exported;
	char readonly;
	char kind;
	char integer;
	struct elem *el;
	int nel, elcap;
};

struct saved {
	struct var v;
	int had;
	int frame;
};

char **pos_v;
int pos_n;

static struct var *vars;
static int nvars, vcap;
static struct saved *saved;
static int nsaved, scap, frame;
static char **envp_cache;
static unsigned int seed;
static long started;
static char special[32];

static long now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec;
}

static int find(const char *name)
{
	int i;
	for (i = 0; i < nvars; i++)
		if (!strcmp(vars[i].name, name))
			return i;
	return -1;
}

static void clear_elems(struct var *v)
{
	int i;
	for (i = 0; i < v->nel; i++) {
		free(v->el[i].key);
		free(v->el[i].val);
	}
	free(v->el);
	v->el = NULL;
	v->nel = v->elcap = 0;
}

static struct elem *elem_find(struct var *v, long idx, const char *key, int create)
{
	int lo = 0, hi = v->nel, mid, i;
	if (v->kind == 2) {
		for (i = 0; i < v->nel; i++)
			if (!strcmp(v->el[i].key, key))
				return &v->el[i];
		i = v->nel;
	} else {
		while (lo < hi) {
			mid = (lo + hi) / 2;
			if (v->el[mid].idx == idx)
				return &v->el[mid];
			if (v->el[mid].idx < idx)
				lo = mid + 1;
			else
				hi = mid;
		}
		i = lo;
	}
	if (!create)
		return NULL;
	if (v->nel == v->elcap) {
		v->elcap = v->elcap ? v->elcap * 2 : 8;
		v->el = xrealloc(v->el, v->elcap * sizeof *v->el);
	}
	memmove(&v->el[i + 1], &v->el[i], (v->nel - i) * sizeof *v->el);
	v->nel++;
	v->el[i].idx = idx;
	v->el[i].key = key ? xstrdup(key) : NULL;
	v->el[i].val = NULL;
	return &v->el[i];
}

static const char *scalar_of(struct var *v)
{
	struct elem *e;
	if (!v->kind)
		return v->value;
	e = elem_find(v, 0, "0", 0);
	return e ? e->val : NULL;
}

const char *var_get(const char *name)
{
	int i;
	if (!strcmp(name, "RANDOM")) {
		seed = seed * 1103515245 + 12345;
		snprintf(special, sizeof special, "%u", (seed >> 16) & 0x7fff);
		return special;
	}
	if (!strcmp(name, "SECONDS")) {
		snprintf(special, sizeof special, "%ld", now() - started);
		return special;
	}
	i = find(name);
	return i < 0 ? NULL : scalar_of(&vars[i]);
}

int var_is_set(const char *name)
{
	return var_get(name) != NULL;
}

static int new_var(const char *name)
{
	int i;
	if (nvars == vcap) {
		vcap = vcap ? vcap * 2 : 64;
		vars = xrealloc(vars, vcap * sizeof *vars);
	}
	i = nvars++;
	memset(&vars[i], 0, sizeof vars[i]);
	vars[i].name = xstrdup(name);
	return i;
}

static char *int_value(struct var *v, const char *value)
{
	char buf[32];
	long n = 0;
	if (!v->integer)
		return xstrdup(value);
	if (arith_eval(value, &n) < 0)
		n = 0;
	snprintf(buf, sizeof buf, "%ld", n);
	return xstrdup(buf);
}

static int set_raw(const char *name, const char *value, int export)
{
	int i = find(name);
	char *v;
	if (i >= 0 && vars[i].kind) {
		struct elem *e;
		v = int_value(&vars[i], value);
		i = find(name);
		e = elem_find(&vars[i], 0, "0", 1);
		free(e->val);
		e->val = v;
		if (export)
			vars[i].exported = 1;
		return 0;
	}
	if (i >= 0) {
		v = int_value(&vars[i], value);
		free(vars[i].value);
		vars[i].value = v;
	} else {
		i = new_var(name);
		vars[i].value = xstrdup(value);
	}
	if (export)
		vars[i].exported = 1;
	return 0;
}

int var_set(const char *name, const char *value, int export)
{
	int i = find(name);
	if (i >= 0 && vars[i].readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	if (!strcmp(name, "RANDOM"))
		seed = atoi(value);
	return set_raw(name, value, export);
}

static void unset_raw(int i)
{
	clear_elems(&vars[i]);
	free(vars[i].name);
	free(vars[i].value);
	memmove(&vars[i], &vars[i + 1], (nvars - i - 1) * sizeof *vars);
	nvars--;
}

int var_unset(const char *name)
{
	int i = find(name);
	if (i < 0)
		return 0;
	if (vars[i].readonly) {
		sherr("%s: cannot unset: readonly variable\n", name);
		return -1;
	}
	unset_raw(i);
	return 0;
}

int var_export(const char *name, int on)
{
	int i = find(name);
	if (i < 0) {
		if (!on)
			return 0;
		set_raw(name, "", 1);
		return 0;
	}
	vars[i].exported = on;
	return 0;
}

int var_readonly(const char *name)
{
	int i = find(name);
	if (i < 0) {
		set_raw(name, "", 0);
		i = find(name);
	}
	vars[i].readonly = 1;
	return 0;
}

char **var_environ(void)
{
	int i, n = 0;
	size_t a, b;
	if (envp_cache) {
		for (i = 0; envp_cache[i]; i++)
			free(envp_cache[i]);
		free(envp_cache);
	}
	envp_cache = xmalloc((nvars + 1) * sizeof *envp_cache);
	for (i = 0; i < nvars; i++) {
		if (!vars[i].exported || vars[i].kind || !vars[i].value)
			continue;
		a = strlen(vars[i].name);
		b = strlen(vars[i].value);
		envp_cache[n] = xmalloc(a + b + 2);
		memcpy(envp_cache[n], vars[i].name, a);
		envp_cache[n][a] = '=';
		memcpy(envp_cache[n] + a + 1, vars[i].value, b + 1);
		n++;
	}
	envp_cache[n] = NULL;
	return envp_cache;
}

static void dq_print(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		if (strchr("\"\\$`", *s))
			putchar('\\');
		putchar(*s);
	}
	putchar('"');
}

static void print_array(struct var *v)
{
	int i;
	printf("%s=(", v->name);
	for (i = 0; i < v->nel; i++) {
		if (v->kind == 2) {
			printf("[");
			if (strpbrk(v->el[i].key, " \t\n\"'\\$`;&|<>()*?[]"))
				dq_print(v->el[i].key);
			else
				printf("%s", v->el[i].key);
			printf("]=");
		} else {
			printf("[%ld]=", v->el[i].idx);
		}
		dq_print(v->el[i].val);
		if (v->kind == 2 || i + 1 < v->nel)
			putchar(' ');
	}
	printf(")\n");
}

void var_print_decl(const char *name);

void var_list(int mode)
{
	int *order = xmalloc((nvars + 1) * sizeof *order), i, j, t;
	char *q;
	for (i = 0; i < nvars; i++)
		order[i] = i;
	for (i = 1; i < nvars; i++) {
		t = order[i];
		for (j = i; j > 0 && strcmp(vars[order[j - 1]].name, vars[t].name) > 0; j--)
			order[j] = order[j - 1];
		order[j] = t;
	}
	for (i = 0; i < nvars; i++) {
		struct var *v = &vars[order[i]];
		if (mode == 3) {
			var_print_decl(v->name);
			continue;
		}
		if ((mode == 1 && !v->exported) || (mode == 2 && !v->readonly))
			continue;
		if (v->kind) {
			if (mode)
				printf("declare -%c%s%s ", v->kind == 2 ? 'A' : 'a', v->exported ? "x" : "", v->readonly ? "r" : "");
			print_array(v);
			continue;
		}
		if (!v->value) {
			if (mode)
				printf("%s%s\n", mode == 1 ? "declare -x " : "declare -r ", v->name);
			continue;
		}
		q = shell_quote(v->value);
		printf("%s%s=%s\n", mode == 1 ? "declare -x " : mode == 2 ? "declare -r " : "", v->name, q);
		free(q);
	}
	free(order);
}

void var_init(char **e)
{
	char cwd[4096], num[16];
	const char *lvl;
	int n;

	started = now();
	seed = getpid() ^ (unsigned int)started;
	for (; e && *e; e++) {
		n = name_len(*e);
		if (n && (*e)[n] == '=') {
			char *name = xstrndup(*e, n);
			set_raw(name, *e + n + 1, 1);
			free(name);
		}
	}
	if (!var_get("PATH"))
		set_raw("PATH", "/bin", 1);
	if (getcwd(cwd, sizeof cwd))
		set_raw("PWD", cwd, 1);
	lvl = var_get("SHLVL");
	snprintf(num, sizeof num, "%d", (lvl ? atoi(lvl) : 0) + 1);
	set_raw("SHLVL", num, 1);
	if (!var_get("PS2"))
		set_raw("PS2", "> ", 0);
	if (!var_get("PS4"))
		set_raw("PS4", "+ ", 0);
	set_raw("BSH_VERSION", "1.0", 0);
}

const char *ifs(void)
{
	const char *v = var_get("IFS");
	return v ? v : " \t\n";
}

void local_push(void)
{
	frame++;
}

static void copy_var(struct var *dst, const struct var *src)
{
	int i;
	*dst = *src;
	dst->name = xstrdup(src->name);
	dst->value = src->value ? xstrdup(src->value) : NULL;
	dst->el = src->nel ? xmalloc(src->nel * sizeof *dst->el) : NULL;
	dst->elcap = src->nel;
	for (i = 0; i < src->nel; i++) {
		dst->el[i].idx = src->el[i].idx;
		dst->el[i].key = src->el[i].key ? xstrdup(src->el[i].key) : NULL;
		dst->el[i].val = xstrdup(src->el[i].val);
	}
}

int local_declared(const char *name)
{
	int i;
	for (i = nsaved - 1; i >= 0 && saved[i].frame == frame; i--)
		if (!strcmp(saved[i].v.name, name))
			return 1;
	return 0;
}

void local_declare(const char *name)
{
	int i;
	if (!frame || local_declared(name))
		return;
	if (nsaved == scap) {
		scap = scap ? scap * 2 : 32;
		saved = xrealloc(saved, scap * sizeof *saved);
	}
	i = find(name);
	memset(&saved[nsaved], 0, sizeof saved[nsaved]);
	if (i >= 0) {
		copy_var(&saved[nsaved].v, &vars[i]);
		saved[nsaved].had = 1;
	} else {
		saved[nsaved].v.name = xstrdup(name);
	}
	saved[nsaved].frame = frame;
	nsaved++;
}

void local_pop(void)
{
	struct saved *s;
	int i;
	while (nsaved && saved[nsaved - 1].frame == frame) {
		s = &saved[--nsaved];
		if ((i = find(s->v.name)) >= 0)
			unset_raw(i);
		if (s->had) {
			i = new_var(s->v.name);
			free(vars[i].name);
			vars[i] = s->v;
		} else {
			free(s->v.name);
		}
	}
	frame--;
}

static void pos_free(void)
{
	int i;
	for (i = 0; i < pos_n; i++)
		free(pos_v[i]);
	free(pos_v);
	pos_v = NULL;
	pos_n = 0;
}

void pos_set(int n, char **v)
{
	char **nv = xmalloc((n + 1) * sizeof *nv);
	int i;
	for (i = 0; i < n; i++)
		nv[i] = xstrdup(v[i]);
	nv[n] = NULL;
	pos_free();
	pos_v = nv;
	pos_n = n;
}

void pos_save(struct posave *s)
{
	s->v = pos_v;
	s->n = pos_n;
	pos_v = NULL;
	pos_n = 0;
}

void pos_restore(struct posave *s)
{
	pos_free();
	pos_v = s->v;
	pos_n = s->n;
}

void pos_shift(int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(pos_v[i]);
	memmove(pos_v, pos_v + n, (pos_n - n + 1) * sizeof *pos_v);
	pos_n -= n;
}

int arr_kind(const char *name)
{
	int i = find(name);
	return i < 0 ? -1 : vars[i].kind;
}

int arr_make(const char *name, int kind)
{
	int i = find(name);
	struct var *v;
	if (i < 0)
		i = new_var(name);
	v = &vars[i];
	if (v->kind == kind)
		return 0;
	if (v->kind) {
		sherr("%s: cannot convert %s to %s array\n", name, v->kind == 1 ? "indexed" : "associative",
			kind == 1 ? "indexed" : "associative");
		return -1;
	}
	if (v->readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	v->kind = kind;
	if (v->value) {
		struct elem *e = elem_find(v, 0, "0", 1);
		e->val = v->value;
		v->value = NULL;
	}
	return 0;
}

int arr_clear(const char *name, int kind)
{
	int i = find(name);
	if (i >= 0 && vars[i].readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	if (i >= 0 && vars[i].kind && vars[i].kind != kind) {
		sherr("%s: cannot convert %s to %s array\n", name, vars[i].kind == 1 ? "indexed" : "associative",
			kind == 1 ? "indexed" : "associative");
		return -1;
	}
	if (i >= 0 && vars[i].kind) {
		clear_elems(&vars[i]);
		return 0;
	}
	if (i >= 0) {
		free(vars[i].value);
		vars[i].value = NULL;
	}
	return arr_make(name, kind);
}

int arr_set(const char *name, long idx, const char *key, const char *val, int append)
{
	int i = find(name);
	struct elem *e;
	char *nv;
	if (i >= 0 && vars[i].readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	if (i < 0 || !vars[i].kind) {
		if (arr_make(name, key ? 2 : 1) < 0)
			return -1;
		i = find(name);
	}
	{
		char kbuf[32];
		const char *k = key;
		const char *old;
		if (vars[i].kind == 2 && !k) {
			snprintf(kbuf, sizeof kbuf, "%ld", idx);
			k = kbuf;
		}
		e = elem_find(&vars[i], idx, vars[i].kind == 2 ? k : NULL, 0);
		old = e ? e->val : NULL;
		if (vars[i].integer && append) {
			char buf[64];
			long a = 0, b = 0;
			char *o = xstrdup(old ? old : "0");
			arith_eval(o, &a);
			free(o);
			arith_eval(val, &b);
			snprintf(buf, sizeof buf, "%ld", a + b);
			nv = xstrdup(buf);
		} else if (append && old) {
			nv = xmalloc(strlen(old) + strlen(val) + 1);
			strcpy(nv, old);
			strcat(nv, val);
		} else {
			nv = int_value(&vars[i], val);
		}
		i = find(name);
		if (i < 0 || !vars[i].kind) {
			free(nv);
			return -1;
		}
		e = elem_find(&vars[i], idx, vars[i].kind == 2 ? k : NULL, 1);
		free(e->val);
		e->val = nv;
	}
	return 0;
}

int arr_count(const char *name)
{
	int i = find(name);
	if (i < 0)
		return 0;
	if (!vars[i].kind)
		return vars[i].value != NULL;
	return vars[i].nel;
}

const char *arr_get(const char *name, long idx, const char *key)
{
	int i = find(name);
	struct elem *e;
	if (i < 0)
		return NULL;
	if (!vars[i].kind)
		return (vars[i].value && idx == 0 && (!key || !strcmp(key, "0"))) ? vars[i].value : NULL;
	e = elem_find(&vars[i], idx, key, 0);
	return e ? e->val : NULL;
}

int arr_unset(const char *name, long idx, const char *key)
{
	int i = find(name), j;
	struct elem *e;
	if (i < 0)
		return 0;
	if (vars[i].readonly) {
		sherr("%s: cannot unset: readonly variable\n", name);
		return -1;
	}
	if (!vars[i].kind) {
		if (idx == 0)
			unset_raw(i);
		return 0;
	}
	e = elem_find(&vars[i], idx, key, 0);
	if (!e)
		return 0;
	j = e - vars[i].el;
	free(e->key);
	free(e->val);
	memmove(&vars[i].el[j], &vars[i].el[j + 1], (vars[i].nel - j - 1) * sizeof *e);
	vars[i].nel--;
	return 0;
}

long arr_max(const char *name)
{
	int i = find(name);
	if (i < 0)
		return -1;
	if (!vars[i].kind)
		return vars[i].value ? 0 : -1;
	return vars[i].nel ? vars[i].el[vars[i].nel - 1].idx : -1;
}

int arr_list(const char *name, char ***vals, char ***keys)
{
	int i = find(name), j, n;
	char buf[32];
	*vals = NULL;
	if (keys)
		*keys = NULL;
	if (i < 0)
		return 0;
	if (!vars[i].kind) {
		if (!vars[i].value)
			return 0;
		*vals = xmalloc(sizeof **vals);
		(*vals)[0] = xstrdup(vars[i].value);
		if (keys) {
			*keys = xmalloc(sizeof **keys);
			(*keys)[0] = xstrdup("0");
		}
		return 1;
	}
	n = vars[i].nel;
	*vals = xmalloc((n + 1) * sizeof **vals);
	if (keys)
		*keys = xmalloc((n + 1) * sizeof **keys);
	for (j = 0; j < n; j++) {
		(*vals)[j] = xstrdup(vars[i].el[j].val);
		if (keys) {
			if (vars[i].kind == 2) {
				(*keys)[j] = xstrdup(vars[i].el[j].key);
			} else {
				snprintf(buf, sizeof buf, "%ld", vars[i].el[j].idx);
				(*keys)[j] = xstrdup(buf);
			}
		}
	}
	return n;
}

void var_set_integer(const char *name, int on)
{
	int i = find(name);
	if (i < 0)
		i = new_var(name);
	vars[i].integer = on;
}

int var_declared(const char *name)
{
	return find(name) >= 0;
}

int var_flags(const char *name, int *exported, int *readonly, int *integer)
{
	int i = find(name);
	if (i < 0)
		return -1;
	*exported = vars[i].exported;
	*readonly = vars[i].readonly;
	*integer = vars[i].integer;
	return vars[i].kind;
}

void var_print_decl(const char *name)
{
	int i = find(name);
	struct var *v;
	char flags[8];
	int n = 0;
	char *q;
	if (i < 0)
		return;
	v = &vars[i];
	if (v->kind)
		flags[n++] = v->kind == 2 ? 'A' : 'a';
	if (v->integer)
		flags[n++] = 'i';
	if (v->readonly)
		flags[n++] = 'r';
	if (v->exported)
		flags[n++] = 'x';
	if (!n)
		flags[n++] = '-';
	flags[n] = 0;
	printf("declare -%s ", flags);
	if (v->kind) {
		print_array(v);
	} else if (v->value) {
		printf("%s=", v->name);
		dq_print(v->value);
		putchar('\n');
	} else {
		printf("%s\n", v->name);
	}
	(void)q;
}
