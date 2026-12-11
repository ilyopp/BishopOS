#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bsh.h"

struct var {
	char *name;
	char *value;
	char exported;
	char readonly;
};

struct saved {
	char *name;
	char *value;
	int had;
	char exported;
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
	return i < 0 ? NULL : vars[i].value;
}

int var_is_set(const char *name)
{
	return var_get(name) != NULL;
}

static int set_raw(const char *name, const char *value, int export)
{
	int i = find(name);
	char *v = xstrdup(value);
	if (i >= 0) {
		free(vars[i].value);
		vars[i].value = v;
	} else {
		if (nvars == vcap) {
			vcap = vcap ? vcap * 2 : 64;
			vars = xrealloc(vars, vcap * sizeof *vars);
		}
		i = nvars++;
		vars[i].name = xstrdup(name);
		vars[i].value = v;
		vars[i].exported = 0;
		vars[i].readonly = 0;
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
		if (!vars[i].exported)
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
		if ((mode == 1 && !v->exported) || (mode == 2 && !v->readonly))
			continue;
		q = shell_quote(v->value);
		printf("%s%s=%s\n", mode == 1 ? "export " : mode == 2 ? "readonly " : "", v->name, q);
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

void local_declare(const char *name)
{
	int i;
	const char *v;
	for (i = nsaved - 1; i >= 0 && saved[i].frame == frame; i--)
		if (!strcmp(saved[i].name, name))
			return;
	if (nsaved == scap) {
		scap = scap ? scap * 2 : 32;
		saved = xrealloc(saved, scap * sizeof *saved);
	}
	i = find(name);
	v = i >= 0 ? vars[i].value : NULL;
	saved[nsaved].name = xstrdup(name);
	saved[nsaved].value = v ? xstrdup(v) : NULL;
	saved[nsaved].had = v != NULL;
	saved[nsaved].exported = i >= 0 && vars[i].exported;
	saved[nsaved].frame = frame;
	nsaved++;
}

void local_pop(void)
{
	struct saved *s;
	int i;
	while (nsaved && saved[nsaved - 1].frame == frame) {
		s = &saved[--nsaved];
		if (s->had) {
			set_raw(s->name, s->value, 0);
			vars[find(s->name)].exported = s->exported;
		} else if ((i = find(s->name)) >= 0) {
			unset_raw(i);
		}
		free(s->name);
		free(s->value);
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
