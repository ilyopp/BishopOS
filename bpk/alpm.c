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

struct hook {
	char *file;
	int ops, type, needs, post;
	char **targets, *exec;
	int ntargets;
};

enum { T_PATH, T_PACKAGE };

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

static int parse_hook(const char *path, struct hook *h)
{
	char *text = read_file(path), *line, *next, *section = "";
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
			continue;
		}
		eq = strchr(key, '=');
		val = eq ? trim(eq + 1) : "";
		if (eq)
			*eq = 0;
		key = trim(key);
		if (!strcmp(section, "[Trigger]")) {
			if (!strcmp(key, "Operation"))
				h->ops |= !strcmp(val, "Install") ? OP_INSTALL : !strcmp(val, "Upgrade") ? OP_UPGRADE :
					  !strcmp(val, "Remove") ? OP_REMOVE : 0;
			else if (!strcmp(key, "Type"))
				h->type = !strcmp(val, "Package") ? T_PACKAGE : T_PATH;
			else if (!strcmp(key, "Target")) {
				h->targets = xrealloc(h->targets, (h->ntargets + 1) * sizeof *h->targets);
				h->targets[h->ntargets++] = xstrdup(val);
			}
		} else if (!strcmp(section, "[Action]")) {
			if (!strcmp(key, "When"))
				h->post = !strcmp(val, "PostTransaction");
			else if (!strcmp(key, "Exec"))
				h->exec = xstrdup(val);
			else if (!strcmp(key, "NeedsTargets"))
				h->needs = 1;
		}
	}
	free(text);
	return h->exec && h->ntargets && h->ops ? 0 : -1;
}

static void free_hook(struct hook *h)
{
	free_words(h->targets, h->ntargets);
	free(h->exec);
	free(h->file);
}

static int matches(const struct hook *h, const char *x)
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
				free_words(h.targets, h.ntargets);
				free(h.exec);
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

static void run_hook(const struct source *s, const char *sysroot, const struct hook *h, char **targets, int nt)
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
		run_in(s, argv);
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
	if (!WIFEXITED(st) || WEXITSTATUS(st))
		warn("%s: the %s hook failed", s->name, h->file);
}

void alpm_hooks(const struct source *s, const char *sysroot, char **names, int nnames, int op)
{
	char *sys = fmt("%s/usr/share/libalpm/hooks", root), *etc = fmt("%s/etc/pacman.d/hooks", root);
	struct hook *v = NULL;
	char **paths = NULL;
	size_t npaths = 0;
	int n = 0, i, j;
	add_hooks(sys, &v, &n);
	add_hooks(etc, &v, &n);
	qsort(v, n, sizeof *v, cmphook);
	for (i = 0; i < nnames; i++) {
		struct pkg *p = db_load(names[i]);
		size_t k;
		for (k = 0; p && k < p->nent; k++) {
			paths = xrealloc(paths, (npaths + 1) * sizeof *paths);
			paths[npaths++] = xstrdup(p->ent[k].path);
		}
		free_pkg(p);
	}
	qsort(paths, npaths, sizeof *paths, cmpstr);
	for (i = 0; i < n; i++) {
		char **hit = NULL;
		int nhit = 0;
		size_t k;
		if (!v[i].post || !(v[i].ops & op))
			continue;
		if (v[i].type == T_PACKAGE) {
			for (j = 0; j < nnames; j++)
				if (matches(&v[i], names[j])) {
					hit = xrealloc(hit, (nhit + 1) * sizeof *hit);
					hit[nhit++] = names[j];
				}
		} else {
			for (k = 0; k < npaths; k++)
				if ((!k || strcmp(paths[k], paths[k - 1])) && matches(&v[i], paths[k])) {
					hit = xrealloc(hit, (nhit + 1) * sizeof *hit);
					hit[nhit++] = paths[k];
				}
		}
		if (nhit)
			run_hook(s, sysroot, &v[i], hit, nhit);
		free(hit);
	}
	for (i = 0; i < n; i++)
		free_hook(&v[i]);
	free(v);
	free_words(paths, npaths);
	free(sys);
	free(etc);
}
