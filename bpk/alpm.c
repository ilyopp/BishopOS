#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "source.h"

struct trig {
	int ops, type;
	char **targets;
	int ntargets;
};

struct hook {
	char *file;
	int needs, when, abort;
	char *exec;
	struct trig *t;
	int nt;
};

enum { T_PATH, T_PACKAGE };
enum { W_NONE, W_PRE, W_POST };

struct alpm {
	const struct source *s;
	struct hook *v;
	int n;
	char **names, **paths;
	int *ops, nnames;
	int *pops;
	size_t npaths;
};

static char *trim(char *s)
{
	char *e;
	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		*--e = 0;
	return s;
}

static void free_hook(struct hook *h)
{
	int i;
	for (i = 0; i < h->nt; i++)
		free_words(h->t[i].targets, h->t[i].ntargets);
	free(h->t);
	free(h->exec);
	free(h->file);
}

static int parse_hook(const char *path, struct hook *h)
{
	char *text = read_file(path), *line, *next, *section = "";
	int i;
	memset(h, 0, sizeof *h);
	if (!text)
		return -1;
	for (line = text; *line; line = next) {
		char *key, *val, *eq;
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = 0;
		key = trim(line);
		if (*key == '#' || !*key)
			continue;
		if (*key == '[') {
			section = key;
			if (!strcmp(section, "[Trigger]")) {
				h->t = xrealloc(h->t, (h->nt + 1) * sizeof *h->t);
				memset(&h->t[h->nt++], 0, sizeof *h->t);
			}
			continue;
		}
		eq = strchr(key, '=');
		val = eq ? trim(eq + 1) : "";
		if (eq)
			*eq = 0;
		key = trim(key);
		if (!strcmp(section, "[Trigger]")) {
			struct trig *t = &h->t[h->nt - 1];
			if (!strcmp(key, "Operation"))
				t->ops |= !strcmp(val, "Install") ? OP_INSTALL : !strcmp(val, "Upgrade") ? OP_UPGRADE :
					  !strcmp(val, "Remove") ? OP_REMOVE : 0;
			else if (!strcmp(key, "Type"))
				t->type = !strcmp(val, "Package") ? T_PACKAGE : T_PATH;
			else if (!strcmp(key, "Target")) {
				t->targets = xrealloc(t->targets, (t->ntargets + 1) * sizeof *t->targets);
				t->targets[t->ntargets++] = xstrdup(val);
			}
		} else if (!strcmp(section, "[Action]")) {
			if (!strcmp(key, "When"))
				h->when = !strcmp(val, "PostTransaction") ? W_POST : !strcmp(val, "PreTransaction") ? W_PRE : W_NONE;
			else if (!strcmp(key, "Exec"))
				h->exec = xstrdup(val);
			else if (!strcmp(key, "NeedsTargets"))
				h->needs = 1;
			else if (!strcmp(key, "AbortOnFail"))
				h->abort = 1;
		}
	}
	free(text);
	for (i = 0; i < h->nt; i++)
		if (!h->t[i].ntargets || !h->t[i].ops)
			return -1;
	return h->exec && h->nt && h->when != W_NONE ? 0 : -1;
}

static int matches(const struct trig *h, const char *x)
{
	int i, m = 0;
	for (i = 0; i < h->ntargets; i++) {
		const char *t = h->targets[i];
		int neg = *t == '!';
		if (!fnmatch(t + neg, x, 0))
			m = !neg;
	}
	return m;
}

static int cmpstr(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void add_hooks(const char *dir, struct hook **v, int *n)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d)
		return;
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		char *path;
		struct hook h;
		int i;
		struct stat st;
		if (l < 6 || strcmp(e->d_name + l - 5, ".hook") || e->d_name[0] == '.')
			continue;
		for (i = 0; i < *n && strcmp((*v)[i].file, e->d_name); i++)
			;
		path = fmt("%s/%s", dir, e->d_name);
		if (i < *n) {
			free_hook(&(*v)[i]);
			(*v)[i] = (*v)[--*n];
		}
		if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < (1 << 20)) {
			if (!parse_hook(path, &h)) {
				h.file = xstrdup(e->d_name);
				*v = xrealloc(*v, (*n + 1) * sizeof **v);
				(*v)[(*n)++] = h;
			} else {
				warn("%s: not a hook bpk can read, skipped", path);
				free_hook(&h);
			}
		}
		free(path);
	}
	closedir(d);
}

static int cmphook(const void *a, const void *b)
{
	return strcmp(((const struct hook *)a)->file, ((const struct hook *)b)->file);
}

static int run_hook(const struct source *s, const char *sysroot, const struct hook *h, char **targets, int nt)
{
	int p[2], st, i;
	pid_t pid;
	char *argv[] = { "sh", "-c", h->exec, NULL };
	if (pipe(p) < 0)
		die("pipe: %s", strerror(errno));
	fflush(NULL);
	pid = fork();
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (!pid) {
		close(p[1]);
		dup2(p[0], 0);
		close(p[0]);
		root = sysroot;
		run_script(s, argv);
		_exit(127);
	}
	close(p[0]);
	for (i = 0; h->needs && i < nt; i++)
		if (dprintf(p[1], "%s\n", targets[i]) < 0)
			break;
	close(p[1]);
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR)
			die("waitpid: %s", strerror(errno));
	if (!WIFEXITED(st) || WEXITSTATUS(st)) {
		warn("%s: the %s hook failed", s->name, h->file);
		return -1;
	}
	return 0;
}

static void add_path(struct alpm *a, const char *path, int op)
{
	a->paths = xrealloc(a->paths, (a->npaths + 1) * sizeof *a->paths);
	a->pops = xrealloc(a->pops, (a->npaths + 1) * sizeof *a->pops);
	a->paths[a->npaths] = xstrdup(path);
	a->pops[a->npaths++] = op;
}

struct alpm *alpm_open(const struct source *s, char **names, const int *ops, int nnames)
{
	char *sys = fmt("%s/usr/share/libalpm/hooks", root), *etc = fmt("%s/etc/pacman.d/hooks", root);
	struct alpm *a = xmalloc(sizeof *a);
	int i;
	memset(a, 0, sizeof *a);
	a->s = s;
	add_hooks(sys, &a->v, &a->n);
	add_hooks(etc, &a->v, &a->n);
	qsort(a->v, a->n, sizeof *a->v, cmphook);
	a->names = xmalloc((nnames + 1) * sizeof *a->names);
	a->ops = xmalloc((nnames + 1) * sizeof *a->ops);
	for (i = 0; i < nnames; i++) {
		struct pkg *p = db_load(names[i]);
		size_t k;
		a->names[i] = xstrdup(names[i]);
		a->ops[i] = ops[i];
		for (k = 0; p && k < p->nent; k++)
			add_path(a, p->ent[k].path, ops[i]);
		free_pkg(p);
	}
	a->nnames = nnames;
	free(sys);
	free(etc);
	return a;
}

int alpm_run(struct alpm *a, const char *sysroot, int pre)
{
	int i, j, ret = 0;
	for (i = 0; i < a->n; i++) {
		struct hook *h = &a->v[i];
		char **hit = NULL;
		int nhit = 0;
		size_t k;
		if (h->when != (pre ? W_PRE : W_POST))
			continue;
		for (j = 0; j < h->nt; j++) {
			const struct trig *t = &h->t[j];
			if (t->type == T_PACKAGE) {
				int m;
				for (m = 0; m < a->nnames; m++)
					if ((t->ops & a->ops[m]) && matches(t, a->names[m])) {
						hit = xrealloc(hit, (nhit + 1) * sizeof *hit);
						hit[nhit++] = a->names[m];
					}
			} else
				for (k = 0; k < a->npaths; k++)
					if ((t->ops & a->pops[k]) && matches(t, a->paths[k])) {
						hit = xrealloc(hit, (nhit + 1) * sizeof *hit);
						hit[nhit++] = a->paths[k];
					}
		}
		if (nhit) {
			int m, u = 0;
			qsort(hit, nhit, sizeof *hit, cmpstr);
			for (m = 0; m < nhit; m++)
				if (!u || strcmp(hit[m], hit[u - 1]))
					hit[u++] = hit[m];
			if (run_hook(a->s, sysroot, h, hit, u) < 0 && pre && h->abort)
				ret = -1;
		}
		free(hit);
		if (ret)
			break;
	}
	return ret;
}

void alpm_close(struct alpm *a)
{
	int i;
	for (i = 0; i < a->n; i++)
		free_hook(&a->v[i]);
	free(a->v);
	free_words(a->names, a->nnames);
	free_words(a->paths, a->npaths);
	free(a->ops);
	free(a->pops);
	free(a);
}
