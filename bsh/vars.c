#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/utsname.h>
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
	char ref;
	char casing;
	struct elem *el;
	int nel, elcap;
	unsigned int hash;
	int next;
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
static int *heads, nheads;
static struct saved *saved;
static int nsaved, scap, frame;
static char **envp_cache;
static unsigned int seed;
static long started;
static char special[64];
static int nrefs;
static char *last_arg;
static int *pipe_st, pipe_n, pipe_cap, pipe_dirty;
int frames_dirty, sources_dirty = 1;

static long now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec;
}

static unsigned int hash(const char *s)
{
	unsigned int h = 5381;
	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return h;
}

static int raw_find(const char *name)
{
	unsigned int h = hash(name);
	int i;
	if (!nheads)
		return -1;
	for (i = heads[h & (nheads - 1)]; i >= 0; i = vars[i].next)
		if (vars[i].hash == h && !strcmp(vars[i].name, name))
			return i;
	return -1;
}

static void link_var(int i)
{
	int *head = &heads[vars[i].hash & (nheads - 1)];
	vars[i].next = *head;
	*head = i;
}

static void unlink_var(int i)
{
	int *p = &heads[vars[i].hash & (nheads - 1)];
	while (*p != i)
		p = &vars[*p].next;
	*p = vars[i].next;
}

static void place(int i, const struct var *v)
{
	unsigned int h = vars[i].hash;
	int next = vars[i].next;
	vars[i] = *v;
	vars[i].hash = h;
	vars[i].next = next;
}

static void drop_slot(int i)
{
	unlink_var(i);
	if (i != --nvars) {
		unlink_var(nvars);
		vars[i] = vars[nvars];
		link_var(i);
	}
}

static const char *deref(const char *name)
{
	int i, k;
	for (k = 0; nrefs; k++) {
		i = raw_find(name);
		if (i < 0 || !vars[i].ref || !vars[i].value || !*vars[i].value)
			break;
		if (k == 8)
			return "";
		name = vars[i].value;
	}
	return name;
}

static void sync_arrays(const char *name);

static int find(const char *name)
{
	if ((pipe_dirty && *name == 'P') || (frames_dirty && *name == 'F') ||
	    (sources_dirty && *name == 'B') || *name == 'D')
		sync_arrays(name);
	return raw_find(deref(name));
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

static const char *dynamic(const char *name)
{
	struct timeval tv;
	switch (*name) {
	case '_':
		return name[1] ? NULL : last_arg;
	case 'R':
		if (strcmp(name, "RANDOM"))
			return NULL;
		seed = seed * 1103515245 + 12345;
		snprintf(special, sizeof special, "%u", (seed >> 16) & 0x7fff);
		return special;
	case 'S':
		if (strcmp(name, "SECONDS"))
			return NULL;
		snprintf(special, sizeof special, "%ld", now() - started);
		return special;
	case 'E':
		if (strcmp(name, "EPOCHSECONDS") && strcmp(name, "EPOCHREALTIME"))
			return NULL;
		gettimeofday(&tv, NULL);
		if (name[5] == 'S')
			snprintf(special, sizeof special, "%ld", (long)tv.tv_sec);
		else
			snprintf(special, sizeof special, "%ld.%06ld", (long)tv.tv_sec, (long)tv.tv_usec);
		return special;
	}
	return NULL;
}

void var_last_arg(const char *s)
{
	free(last_arg);
	last_arg = xstrdup(s);
}

void pipe_status(const int *sts, int n)
{
	if (n > pipe_cap)
		pipe_st = xrealloc(pipe_st, (pipe_cap = n) * sizeof *pipe_st);
	if (n)
		memcpy(pipe_st, sts, n * sizeof *sts);
	pipe_n = n;
	pipe_dirty = 1;
}

int pipe_copy(int **out)
{
	*out = xmalloc((pipe_n + 1) * sizeof **out);
	if (pipe_n)
		memcpy(*out, pipe_st, pipe_n * sizeof **out);
	return pipe_n;
}

const char *var_get(const char *name)
{
	const char *d;
	int i;
	name = deref(name);
	if (strchr("_RSE", *name) && (d = dynamic(name)))
		return d;
	if (nrefs && strchr(name, '['))
		return ref_peek(name);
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
		nheads = vcap;
		heads = xrealloc(heads, nheads * sizeof *heads);
		for (i = 0; i < nheads; i++)
			heads[i] = -1;
		for (i = 0; i < nvars; i++)
			link_var(i);
	}
	i = nvars++;
	memset(&vars[i], 0, sizeof vars[i]);
	vars[i].name = xstrdup(name);
	vars[i].hash = hash(name);
	link_var(i);
	return i;
}

static void sync_arrays(const char *name)
{
	struct var *v;
	struct elem *e;
	char buf[16];
	int i, k, n;
	if (pipe_dirty && !strcmp(name, "PIPESTATUS")) {
		pipe_dirty = 0;
		n = pipe_n;
	} else if (frames_dirty && !strcmp(name, "FUNCNAME")) {
		frames_dirty = 0;
		n = frame_names();
	} else if (sources_dirty && !strcmp(name, "BASH_SOURCE")) {
		sources_dirty = 0;
		n = frame_sources();
	} else if (!strcmp(name, "DIRSTACK")) {
		n = dirs_count();
	} else {
		return;
	}
	i = raw_find(name);
	if (i < 0) {
		if (!n)
			return;
		i = new_var(name);
	}
	v = &vars[i];
	clear_elems(v);
	free(v->value);
	v->value = NULL;
	v->kind = 1;
	for (k = 0; k < n; k++) {
		e = elem_find(v, k, NULL, 1);
		if (*name == 'P') {
			snprintf(buf, sizeof buf, "%d", pipe_st[k]);
			e->val = xstrdup(buf);
		} else {
			e->val = xstrdup(*name == 'F' ? frame_name(k) : *name == 'B' ? frame_source(k) : dirs_entry(k));
		}
	}
}

static char *int_value(struct var *v, const char *value)
{
	char buf[32], *s, *p;
	long n = 0;
	if (!v->integer) {
		s = xstrdup(value);
		for (p = s; v->casing && *p; p++) {
			if (v->casing == 'l' || (v->casing == 'c' && p > s))
				*p += *p >= 'A' && *p <= 'Z' ? 32 : 0;
			else
				*p -= *p >= 'a' && *p <= 'z' ? 32 : 0;
		}
		return s;
	}
	if (arith_eval(value, &n) < 0)
		n = 0;
	snprintf(buf, sizeof buf, "%ld", n);
	return xstrdup(buf);
}

static int set_raw(const char *name, const char *value, int export)
{
	int i;
	if (opt_allexport)
		export = 1;
	name = deref(name);
	i = find(name);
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
	int i;
	name = deref(name);
	if (nrefs && strchr(name, '['))
		return ref_set(name, value, 0);
	if (!*name) {
		sherr("circular name reference\n");
		return -1;
	}
	i = find(name);
	if (i >= 0 && vars[i].readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	if (!strcmp(name, "RANDOM"))
		seed = atoi(value);
	else if (!strcmp(name, "SECONDS"))
		started = now() - atol(value);
	return set_raw(name, value, export);
}

int var_append(const char *name, const char *add)
{
	size_t a, b, cap = 32;
	int i;
	name = deref(name);
	i = find(name);
	if (i < 0 || !vars[i].value || vars[i].kind || vars[i].readonly || vars[i].integer || vars[i].casing ||
	    vars[i].ref || opt_allexport || strchr("_RSE", *name))
		return 0;
	a = strlen(vars[i].value);
	b = strlen(add);
	while (cap < a + b + 1)
		cap *= 2;
	vars[i].value = xrealloc(vars[i].value, cap);
	memcpy(vars[i].value + a, add, b + 1);
	return 1;
}

static void unset_raw(int i)
{
	clear_elems(&vars[i]);
	free(vars[i].name);
	free(vars[i].value);
	drop_slot(i);
}

int var_unset(const char *name)
{
	struct saved old;
	int i, k;
	name = deref(name);
	if (nrefs && strchr(name, '['))
		return ref_unset(name);
	i = find(name);
	if (i < 0)
		return 0;
	if (vars[i].readonly) {
		sherr("%s: cannot unset: readonly variable\n", name);
		return -1;
	}
	for (k = nsaved - 1; k >= 0; k--)
		if (!strcmp(saved[k].v.name, vars[i].name))
			break;
	if (k < 0 || saved[k].frame == frame) {
		unset_raw(i);
		return 0;
	}
	old = saved[k];
	memmove(&saved[k], &saved[k + 1], (--nsaved - k) * sizeof *saved);
	unset_raw(i);
	if (old.had) {
		i = new_var(old.v.name);
		free(vars[i].name);
		place(i, &old.v);
	} else {
		free(old.v.name);
	}
	return 0;
}

int var_export(const char *name, int on)
{
	int i;
	name = deref(name);
	if (nrefs && strchr(name, '[')) {
		sherr("`%s': not a valid identifier\n", name);
		return -1;
	}
	i = find(name);
	if (i < 0) {
		if (on)
			vars[new_var(name)].exported = 1;
		return 0;
	}
	vars[i].exported = on;
	return 0;
}

int var_readonly(const char *name)
{
	int i;
	name = deref(name);
	if (nrefs && strchr(name, '[')) {
		sherr("`%s': not a valid identifier\n", name);
		return -1;
	}
	i = find(name);
	if (i < 0)
		i = new_var(name);
	vars[i].readonly = 1;
	return 0;
}

char **var_environ(void)
{
	int i, n = 0, k;
	size_t a, b;
	char *fname, *text;
	if (envp_cache) {
		for (i = 0; envp_cache[i]; i++)
			free(envp_cache[i]);
		free(envp_cache);
	}
	for (k = 0; func_exported(k, NULL, NULL) >= 0; k++)
		;
	envp_cache = xmalloc((nvars + k + 1) * sizeof *envp_cache);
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
	for (i = 0; i < k; i++) {
		if (!func_exported(i, &fname, &text))
			continue;
		envp_cache[n] = xmalloc(strlen(fname) + strlen(text) + 16);
		sprintf(envp_cache[n++], "BSH_FUNC_%s%%%%=%s", fname, text);
		free(text);
	}
	envp_cache[n] = NULL;
	return envp_cache;
}

static void dq_put(struct sbuf *o, const char *s)
{
	char *q;
	if (has_ctrl(s)) {
		q = ansi_quote(s);
		sb_puts(o, q);
		free(q);
		return;
	}
	sb_putc(o, '"');
	for (; *s; s++) {
		if (strchr("\"\\$`", *s))
			sb_putc(o, '\\');
		sb_putc(o, *s);
	}
	sb_putc(o, '"');
}

static void put_array(struct sbuf *o, struct var *v)
{
	char num[32];
	int i;
	sb_puts(o, v->name);
	sb_puts(o, "=(");
	for (i = 0; i < v->nel; i++) {
		sb_putc(o, '[');
		if (v->kind == 2) {
			if (strpbrk(v->el[i].key, " \t\n\"'\\$`;&|<>()*?[]"))
				dq_put(o, v->el[i].key);
			else
				sb_puts(o, v->el[i].key);
		} else {
			snprintf(num, sizeof num, "%ld", v->el[i].idx);
			sb_puts(o, num);
		}
		sb_puts(o, "]=");
		dq_put(o, v->el[i].val);
		if (v->kind == 2 || i + 1 < v->nel)
			sb_putc(o, ' ');
	}
	sb_putc(o, ')');
}

void var_print_decl(const char *name);

void var_list(int mode)
{
	int *order = xmalloc((nvars + 1) * sizeof *order), i, j, t;
	struct sbuf o = { 0 };
	char *q;
	sync_arrays("DIRSTACK");
	sync_arrays("PIPESTATUS");
	sync_arrays("FUNCNAME");
	sync_arrays("BASH_SOURCE");
	order = xrealloc(order, (nvars + 1) * sizeof *order);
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
		if ((mode == 1 && !v->exported) || (mode == 2 && !v->readonly))
			continue;
		if (mode) {
			var_print_decl(v->name);
			continue;
		}
		if (v->kind) {
			put_array(&o, v);
			sb_putc(&o, '\n');
		} else if (v->value) {
			q = shell_quote(v->value);
			sb_puts(&o, v->name);
			sb_putc(&o, '=');
			sb_puts(&o, q);
			sb_putc(&o, '\n');
			free(q);
		}
	}
	if (o.len)
		write_all(1, o.s, o.len);
	free(o.s);
	free(order);
}

static void set_id(const char *name, long id)
{
	char num[16];
	int i = raw_find(name);
	if (i >= 0)
		unset_raw(i);
	snprintf(num, sizeof num, "%ld", id);
	i = new_var(name);
	vars[i].value = xstrdup(num);
	vars[i].integer = vars[i].readonly = 1;
}

void var_init(char **e)
{
	struct utsname u;
	char num[16];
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
		} else if (!strncmp(*e, "BSH_FUNC_", 9)) {
			func_import(*e + 9, strchr(*e, '=') ? strchr(*e, '=') + 1 : "");
		}
	}
	if (!var_get("PATH"))
		set_raw("PATH", "/bin", 1);
	cwd_init(var_get("PWD"));
	set_raw("PWD", cwd_get(), 1);
	set_raw("OPTIND", "1", 0);
	lvl = var_get("SHLVL");
	snprintf(num, sizeof num, "%d", (lvl ? atoi(lvl) : 0) + 1);
	set_raw("SHLVL", num, 1);
	set_raw("IFS", " \t\n", 0);
	vars[find("IFS")].exported = 0;
	if (!var_get("PS2"))
		set_raw("PS2", "> ", 0);
	if (!var_get("PS4"))
		set_raw("PS4", "+ ", 0);
	if (!var_get("HOSTNAME") && uname(&u) == 0)
		set_raw("HOSTNAME", u.nodename, 0);
	set_raw("OSTYPE", "linux-gnu", 0);
	set_raw("HOSTTYPE", "x86_64", 0);
	set_raw("MACHTYPE", "x86_64-pc-linux-gnu", 0);
	set_id("UID", getuid());
	set_id("EUID", geteuid());
	set_id("PPID", getppid());
	var_last_arg(arg0);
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

void local_declare(const char *name, int mode)
{
	struct var old;
	int i;
	if (!frame || local_declared(name))
		return;
	if (nsaved == scap) {
		scap = scap ? scap * 2 : 32;
		saved = xrealloc(saved, scap * sizeof *saved);
	}
	i = raw_find(name);
	memset(&saved[nsaved], 0, sizeof saved[nsaved]);
	if (i >= 0) {
		old = vars[i];
		saved[nsaved].had = 1;
		saved[nsaved].v = old;
		if (mode == 2) {
			memset(&old, 0, sizeof old);
			old.name = xstrdup(name);
			old.exported = vars[i].exported;
			place(i, &old);
		} else {
			copy_var(&vars[i], &old);
			vars[i].exported = old.exported;
			if (mode == 1)
				vars[i].readonly = vars[i].integer = vars[i].ref = vars[i].casing = 0;
		}
	} else {
		if (mode == 2)
			new_var(name);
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
		if ((i = raw_find(s->v.name)) >= 0)
			unset_raw(i);
		if (s->had) {
			i = new_var(s->v.name);
			free(vars[i].name);
			place(i, &s->v);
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
	int i;
	struct var *v;
	name = deref(name);
	if (!*name)
		return -1;
	i = find(name);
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
	int i;
	name = deref(name);
	i = find(name);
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
	int i;
	struct elem *e;
	char *nv;
	name = deref(name);
	i = find(name);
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

void var_set_attr(const char *name, int attr, int on)
{
	int i;
	name = deref(name);
	i = find(name);
	if (i < 0)
		i = new_var(name);
	if (attr == 'i')
		vars[i].integer = on;
	else if (on)
		vars[i].casing = attr;
	else if (vars[i].casing == attr)
		vars[i].casing = 0;
}

const char *var_ref(const char *name)
{
	int i = nrefs ? raw_find(name) : -1;
	return i >= 0 && vars[i].ref ? vars[i].value ? vars[i].value : "" : NULL;
}

void var_swap_global(const char *name)
{
	struct var cur;
	int i = raw_find(name), k, had = i >= 0;
	for (k = 0; k < nsaved && strcmp(saved[k].v.name, name); k++)
		;
	if (k == nsaved)
		return;
	if (had) {
		cur = vars[i];
	} else {
		memset(&cur, 0, sizeof cur);
		cur.name = xstrdup(name);
	}
	if (saved[k].had) {
		if (!had) {
			i = new_var(name);
			free(vars[i].name);
		}
		place(i, &saved[k].v);
	} else {
		free(saved[k].v.name);
		if (had) {
			drop_slot(i);
		}
	}
	saved[k].v = cur;
	saved[k].had = had;
}

int var_set_ref(const char *name, const char *target, int ro)
{
	int i = raw_find(name);
	char *v;
	if (i < 0)
		i = new_var(name);
	if (vars[i].readonly) {
		sherr("%s: readonly variable\n", name);
		return -1;
	}
	if (target) {
		v = xstrdup(target);
		free(vars[i].value);
		vars[i].value = v;
	}
	vars[i].ref = 1;
	vars[i].readonly = ro;
	nrefs = 1;
	return 0;
}

void var_locals(void)
{
	struct strv v = { 0 };
	char *t;
	int i, j;
	for (i = nsaved - 1; i >= 0 && saved[i].frame == frame; i--) {
		if (raw_find(saved[i].v.name) < 0)
			continue;
		strv_push(&v, xstrdup(saved[i].v.name));
		for (j = v.n - 1; j > 0 && strcmp(v.v[j - 1], v.v[j]) > 0; j--) {
			t = v.v[j];
			v.v[j] = v.v[j - 1];
			v.v[j - 1] = t;
		}
	}
	for (i = 0; i < v.n; i++)
		var_print_decl(v.v[i]);
	strv_free(&v);
}

void var_drop_ref(const char *name, int whole)
{
	int i = raw_find(name);
	if (i < 0)
		return;
	if (whole)
		unset_raw(i);
	else
		vars[i].ref = 0;
}

void var_names(const char *prefix, struct strv *out)
{
	size_t n = strlen(prefix);
	int i, j, from = out->n;
	char *t;
	sync_arrays("DIRSTACK");
	sync_arrays("PIPESTATUS");
	sync_arrays("FUNCNAME");
	sync_arrays("BASH_SOURCE");
	for (i = 0; i < nvars; i++) {
		if (strncmp(vars[i].name, prefix, n) || (!vars[i].value && !vars[i].kind))
			continue;
		strv_push(out, xstrdup(vars[i].name));
		for (j = out->n - 1; j > from && strcmp(out->v[j - 1], out->v[j]) > 0; j--) {
			t = out->v[j];
			out->v[j] = out->v[j - 1];
			out->v[j - 1] = t;
		}
	}
}

int var_declared(const char *name)
{
	return find(name) >= 0 || raw_find(name) >= 0;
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

static void attrs(const struct var *v, char *f)
{
	if (v->kind)
		*f++ = v->kind == 2 ? 'A' : 'a';
	if (v->integer)
		*f++ = 'i';
	if (v->ref)
		*f++ = 'n';
	if (v->readonly)
		*f++ = 'r';
	if (v->exported)
		*f++ = 'x';
	if (v->casing)
		*f++ = v->casing;
	*f = 0;
}

void var_attrs(const char *name, char *f)
{
	int i = find(name);
	*f = 0;
	if (i >= 0)
		attrs(&vars[i], f);
}

char *var_statement(const char *name, const char *val)
{
	struct sbuf o = { 0 };
	char f[12], *q;
	int i = find(name);
	if (i < 0)
		return xstrdup("");
	attrs(&vars[i], f);
	if (*f) {
		sb_puts(&o, "declare -");
		sb_puts(&o, f);
		sb_putc(&o, ' ');
	}
	if (vars[i].kind && !val) {
		put_array(&o, &vars[i]);
		return sb_take(&o);
	}
	sb_puts(&o, vars[i].name);
	if (val) {
		q = full_quote(val);
		sb_putc(&o, '=');
		sb_puts(&o, q);
		free(q);
	}
	return sb_take(&o);
}

char *arr_pairs(const char *name)
{
	struct sbuf o = { 0 };
	char num[32];
	int i = find(name), j;
	for (j = 0; i >= 0 && j < vars[i].nel; j++) {
		if (j)
			sb_putc(&o, ' ');
		if (vars[i].kind == 2) {
			sb_puts(&o, vars[i].el[j].key);
		} else {
			snprintf(num, sizeof num, "%ld", vars[i].el[j].idx);
			sb_puts(&o, num);
		}
		sb_putc(&o, ' ');
		dq_put(&o, vars[i].el[j].val);
	}
	if (i >= 0 && vars[i].kind == 2 && vars[i].nel)
		sb_putc(&o, ' ');
	return sb_take(&o);
}

void var_print_decl(const char *name)
{
	struct sbuf o = { 0 };
	char f[12];
	int i;
	if (*name == 'P' || *name == 'F')
		sync_arrays(name);
	i = raw_find(name);
	if (i < 0)
		return;
	attrs(&vars[i], f);
	sb_puts(&o, "declare -");
	sb_puts(&o, *f ? f : "-");
	sb_putc(&o, ' ');
	if (vars[i].kind) {
		put_array(&o, &vars[i]);
	} else {
		sb_puts(&o, vars[i].name);
		if (vars[i].value) {
			sb_putc(&o, '=');
			dq_put(&o, vars[i].value);
		}
	}
	sb_putc(&o, '\n');
	write_all(1, o.s, o.len);
	free(o.s);
}
