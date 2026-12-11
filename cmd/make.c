#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

struct str {
	char *s;
	size_t len, cap;
};

enum { O_DEFAULT, O_ENV, O_FILE, O_ENV_OVERRIDE, O_CMDLINE, O_OVERRIDE, O_AUTO };

struct var {
	char *name, *value;
	const char *file;
	int recursive, origin, export, busy, line;
	struct var *next;
};

struct line {
	char *text, *file;
	int lineno;
};

struct rule {
	char **targets, **prereqs, **order;
	int ntargets, nprereqs, norder;
	struct line *recipe;
	int nrecipe;
	struct rule *next;
};

struct tvar {
	char *name, *value;
	int op;
	struct tvar *next;
};

struct target {
	char *name;
	char **prereqs, **order;
	int nprereqs, norder;
	struct line *recipe;
	int nrecipe, recipe_gen, has_rule, phony, silent, state, failed, remade, explicit_mention;
	long long mtime;
	char *stem;
	struct tvar *vars;
	struct target *next;
};

#define HSIZE 1024

static struct var *vars[HSIZE];
static struct target *targets[HSIZE];
static struct rule *patterns, **pattern_tail = &patterns;
static struct rule *builtins;
static char *default_goal;
static const char *cur_file = "";
static int cur_line;
static int opt_R, opt_n, opt_s, opt_k, opt_i, opt_B, opt_q, opt_e, opt_r, opt_w, opt_no_dir, silent_all, ignore_all, export_all;
static int commands_started, level, stopped;
static char *make_path;

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) {
		dprintf(2, "make: *** virtual memory exhausted.  Stop.\n");
		exit(2);
	}
	return p;
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p) {
		dprintf(2, "make: *** virtual memory exhausted.  Stop.\n");
		exit(2);
	}
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

static char *xstrndup(const char *s, size_t n)
{
	char *d = xmalloc(n + 1);
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

static void sput(struct str *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

static void sputs(struct str *b, const char *s)
{
	sput(b, s, strlen(s));
}

static void sputc(struct str *b, char c)
{
	sput(b, &c, 1);
}

static char *stake(struct str *b)
{
	char *s = b->s ? b->s : xstrdup("");
	b->s = NULL;
	b->len = b->cap = 0;
	return s;
}

static const char *prog(void)
{
	static char buf[32];
	if (!level)
		return "make";
	snprintf(buf, sizeof buf, "make[%d]", level);
	return buf;
}

static void fatal_at(const char *file, int line, const char *msg)
{
	fflush(stdout);
	if (file && *file)
		dprintf(2, "%s:%d: *** %s.  Stop.\n", file, line, msg);
	else
		dprintf(2, "%s: *** %s.  Stop.\n", prog(), msg);
	exit(2);
}

static void fatal(const char *msg)
{
	fatal_at(cur_file, cur_line, msg);
}

static unsigned hash(const char *s)
{
	unsigned h = 5381;
	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return h % HSIZE;
}

static struct var *var_get(const char *name)
{
	struct var *v;
	for (v = vars[hash(name)]; v; v = v->next)
		if (!strcmp(v->name, name))
			return v;
	return NULL;
}

static struct var *var_set(const char *name, const char *value, int recursive, int origin)
{
	struct var *v = var_get(name);
	if (v) {
		if (v->origin > origin && origin != O_AUTO)
			return v;
		free(v->value);
	} else {
		unsigned h = hash(name);
		v = xmalloc(sizeof *v);
		memset(v, 0, sizeof *v);
		v->name = xstrdup(name);
		v->next = vars[h];
		vars[h] = v;
	}
	v->value = xstrdup(value);
	v->recursive = recursive;
	v->origin = origin;
	v->file = cur_file;
	v->line = cur_line;
	return v;
}

static void var_del(const char *name)
{
	struct var **pp, *v;
	for (pp = &vars[hash(name)]; (v = *pp); pp = &v->next)
		if (!strcmp(v->name, name)) {
			*pp = v->next;
			free(v->name);
			free(v->value);
			free(v);
			return;
		}
}

static struct target *tgt_get(const char *name, int create)
{
	unsigned h = hash(name);
	struct target *t;
	for (t = targets[h]; t; t = t->next)
		if (!strcmp(t->name, name))
			return t;
	if (!create)
		return NULL;
	t = xmalloc(sizeof *t);
	memset(t, 0, sizeof *t);
	t->name = xstrdup(name);
	t->next = targets[h];
	targets[h] = t;
	return t;
}

static int is_space(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

static char **split(const char *s, int *n)
{
	char **v = NULL;
	int cap = 0;
	*n = 0;
	for (;;) {
		const char *b;
		while (is_space(*s))
			s++;
		if (!*s)
			break;
		b = s;
		while (*s && !is_space(*s))
			s++;
		if (*n + 2 > cap) {
			cap = cap ? cap * 2 : 8;
			v = xrealloc(v, cap * sizeof *v);
		}
		v[(*n)++] = xstrndup(b, s - b);
	}
	if (!v)
		v = xmalloc(sizeof *v);
	v[*n] = NULL;
	return v;
}

static char **split_escaped(const char *s, int *n)
{
	char **v = xmalloc((strlen(s) / 2 + 2) * sizeof *v);
	*n = 0;
	for (;;) {
		struct str w = { 0 };
		while (is_space(*s))
			s++;
		if (!*s)
			break;
		while (*s && !is_space(*s)) {
			if (*s == '\\' && s[1])
				s++;
			sputc(&w, *s++);
		}
		v[(*n)++] = stake(&w);
	}
	v[*n] = NULL;
	return v;
}

static void free_words(char **v, int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(v[i]);
	free(v);
}

static char *expand(const char *s);

static const char *find_close(const char *p, char open)
{
	char close = open == '(' ? ')' : '}';
	int depth = 1;
	for (; *p; p++) {
		if (*p == open)
			depth++;
		else if (*p == close && !--depth)
			return p;
	}
	return NULL;
}

static int pat_match(const char *pat, const char *s, const char **stem, size_t *stemlen)
{
	const char *pc = strchr(pat, '%');
	size_t pre, post, len = strlen(s);
	if (!pc)
		return !strcmp(pat, s);
	pre = pc - pat;
	post = strlen(pc + 1);
	if (len < pre + post || strncmp(pat, s, pre) || strcmp(pc + 1, s + len - post))
		return 0;
	if (stem) {
		*stem = s + pre;
		*stemlen = len - pre - post;
	}
	return 1;
}

static void pat_subst(struct str *o, const char *rep, const char *stem, size_t stemlen)
{
	const char *pc = strchr(rep, '%');
	if (!pc) {
		sputs(o, rep);
		return;
	}
	sput(o, rep, pc - rep);
	sput(o, stem, stemlen);
	sputs(o, pc + 1);
}

static char *patsubst(const char *pat, const char *rep, const char *text)
{
	struct str o = { 0 };
	int n, i;
	char **w = split(text, &n);
	for (i = 0; i < n; i++) {
		const char *stem;
		size_t sl;
		if (i)
			sputc(&o, ' ');
		if (pat_match(pat, w[i], &stem, &sl))
			pat_subst(&o, rep, stem, sl);
		else
			sputs(&o, w[i]);
	}
	free_words(w, n);
	return stake(&o);
}

static char *strip_ws(const char *s)
{
	struct str o = { 0 };
	int n, i;
	char **w = split(s, &n);
	for (i = 0; i < n; i++) {
		if (i)
			sputc(&o, ' ');
		sputs(&o, w[i]);
	}
	free_words(w, n);
	return stake(&o);
}

static char **split_args(const char *s, int max, int *n)
{
	char **v = xmalloc((max + 1) * sizeof *v);
	const char *b = s;
	int depth = 0;
	*n = 0;
	for (; *s; s++) {
		if (*s == '(' || *s == '{')
			depth++;
		else if (*s == ')' || *s == '}')
			depth--;
		else if (*s == ',' && !depth && *n < max - 1) {
			v[(*n)++] = xstrndup(b, s - b);
			b = s + 1;
		}
	}
	v[(*n)++] = xstrdup(b);
	v[*n] = NULL;
	return v;
}

static char *run_shell(const char *cmd, int *status);

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void words_op(struct str *o, const char *text, int mode, const char *arg)
{
	int n, i;
	char **w = split(text, &n);
	for (i = 0; i < n; i++) {
		char *s = w[i], *slash = strrchr(s, '/'), *dot;
		if (o->len)
			sputc(o, ' ');
		switch (mode) {
		case 0:
			if (slash)
				sput(o, s, slash - s + 1);
			else
				sputs(o, "./");
			break;
		case 1:
			sputs(o, slash ? slash + 1 : s);
			break;
		case 2:
			dot = strrchr(s, '.');
			if (dot && (!slash || dot > slash))
				sputs(o, dot);
			else if (o->len)
				o->s[--o->len] = 0;
			break;
		case 3:
			dot = strrchr(s, '.');
			if (dot && (!slash || dot > slash))
				sput(o, s, dot - s);
			else
				sputs(o, s);
			break;
		case 4:
			sputs(o, s);
			sputs(o, arg);
			break;
		case 5:
			sputs(o, arg);
			sputs(o, s);
			break;
		}
	}
	free_words(w, n);
}

static char *abspath(const char *p)
{
	struct str o = { 0 };
	char cwd[4096];
	const char *s;
	if (*p != '/') {
		if (!getcwd(cwd, sizeof cwd))
			return xstrdup("");
		sputs(&o, cwd);
	}
	for (s = p; *s;) {
		const char *e;
		size_t n;
		while (*s == '/')
			s++;
		if (!*s)
			break;
		e = strchr(s, '/');
		n = e ? (size_t)(e - s) : strlen(s);
		if (n == 1 && *s == '.') {
		} else if (n == 2 && s[0] == '.' && s[1] == '.') {
			char *sl = o.s ? strrchr(o.s, '/') : NULL;
			if (sl) {
				o.len = sl - o.s;
				o.s[o.len] = 0;
			}
		} else {
			sputc(&o, '/');
			sput(&o, s, n);
		}
		s += n;
	}
	if (!o.len)
		sputc(&o, '/');
	return stake(&o);
}

static void parse_text(const char *text, const char *file);

static char *call_func(const char *name, const char *args)
{
	struct str o = { 0 };
	char **a, *x, *y, *z;
	int n, i, nw;
	char **w;
	if (!strcmp(name, "if")) {
		a = split_args(args, 3, &n);
		x = expand(a[0]);
		y = strip_ws(x);
		if (*y)
			z = expand(n > 1 ? a[1] : "");
		else
			z = expand(n > 2 ? a[2] : "");
		free(x);
		free(y);
		free_words(a, n);
		return z;
	}
	if (!strcmp(name, "or") || !strcmp(name, "and")) {
		int and = name[0] == 'a';
		a = split_args(args, 1 << 20, &n);
		z = xstrdup("");
		for (i = 0; i < n; i++) {
			free(z);
			x = expand(a[i]);
			z = strip_ws(x);
			free(x);
			if (and ? !*z : !!*z)
				break;
		}
		if (and && i < n) {
			free(z);
			z = xstrdup("");
		}
		free_words(a, n);
		return z;
	}
	if (!strcmp(name, "foreach")) {
		struct var *v, save;
		int had;
		char *vn, *list;
		a = split_args(args, 3, &n);
		if (n < 3)
			fatal("insufficient number of arguments (2) to function 'foreach'");
		vn = expand(a[0]);
		y = strip_ws(vn);
		free(vn);
		list = expand(a[1]);
		v = var_get(y);
		had = v != NULL;
		if (had) {
			save = *v;
			v->value = NULL;
		}
		w = split(list, &nw);
		for (i = 0; i < nw; i++) {
			v = var_set(y, w[i], 0, O_AUTO);
			x = expand(a[2]);
			if (i && *x)
				sputc(&o, ' ');
			else if (i && !*x && o.len)
				sputc(&o, ' ');
			sputs(&o, x);
			free(x);
		}
		v = var_get(y);
		if (had) {
			if (v) {
				free(v->value);
				v->value = save.value;
				v->recursive = save.recursive;
				v->origin = save.origin;
			}
		} else if (v) {
			var_del(y);
		}
		free_words(w, nw);
		free(list);
		free(y);
		free_words(a, n);
		return stake(&o);
	}
	if (!strcmp(name, "call")) {
		char buf[16], *fn, *body;
		struct var *v;
		struct { char *value; int recursive, origin, had; } saved[32];
		a = split_args(args, 33, &n);
		fn = expand(a[0]);
		y = strip_ws(fn);
		free(fn);
		for (i = 1; i < n && i < 33; i++) {
			snprintf(buf, sizeof buf, "%d", i);
			v = var_get(buf);
			saved[i - 1].had = v != NULL;
			if (v) {
				saved[i - 1].value = xstrdup(v->value);
				saved[i - 1].recursive = v->recursive;
				saved[i - 1].origin = v->origin;
			}
			x = expand(a[i]);
			var_set(buf, x, 0, O_AUTO);
			free(x);
		}
		v = var_get(y);
		if (!v) {
			body = xstrdup("");
		} else if (v->recursive) {
			body = expand(v->value);
		} else {
			body = xstrdup(v->value);
		}
		for (i = 1; i < n && i < 33; i++) {
			snprintf(buf, sizeof buf, "%d", i);
			if (saved[i - 1].had) {
				var_set(buf, saved[i - 1].value, saved[i - 1].recursive, O_AUTO)->origin = saved[i - 1].origin;
				free(saved[i - 1].value);
			} else {
				var_del(buf);
			}
		}
		free(y);
		free_words(a, n);
		return body;
	}
	if (!strcmp(name, "value")) {
		struct var *v;
		x = expand(args);
		y = strip_ws(x);
		v = var_get(y);
		free(x);
		free(y);
		return xstrdup(v ? v->value : "");
	}
	x = expand(args);
	if (!strcmp(name, "eval")) {
		parse_text(x, cur_file);
		free(x);
		return xstrdup("");
	}
	if (!strcmp(name, "shell")) {
		int st;
		char buf[16];
		y = run_shell(x, &st);
		snprintf(buf, sizeof buf, "%d", st);
		var_set(".SHELLSTATUS", buf, 0, O_AUTO);
		free(x);
		return y;
	}
	if (!strcmp(name, "info") || !strcmp(name, "warning") || !strcmp(name, "error")) {
		fflush(stdout);
		if (name[0] == 'i')
			printf("%s\n", x);
		else if (name[0] == 'w')
			dprintf(2, "%s:%d: %s\n", cur_file, cur_line, x);
		else
			fatal(x);
		free(x);
		return xstrdup("");
	}
	if (!strcmp(name, "origin")) {
		static const char *names[] = { "default", "environment", "file", "environment override", "command line", "override", "automatic" };
		struct var *v;
		y = strip_ws(x);
		v = var_get(y);
		free(x);
		free(y);
		return xstrdup(v ? names[v->origin] : "undefined");
	}
	if (!strcmp(name, "flavor")) {
		struct var *v;
		y = strip_ws(x);
		v = var_get(y);
		free(x);
		free(y);
		return xstrdup(!v ? "undefined" : v->recursive ? "recursive" : "simple");
	}
	free(x);
	a = split_args(args, 3, &n);
	for (i = 0; i < n; i++) {
		x = expand(a[i]);
		free(a[i]);
		a[i] = x;
	}
	if (!strcmp(name, "subst") && n == 3) {
		const char *p = a[2], *q;
		size_t fl = strlen(a[0]);
		if (!fl) {
			sputs(&o, p);
			sputs(&o, a[1]);
		} else {
			while ((q = strstr(p, a[0]))) {
				sput(&o, p, q - p);
				sputs(&o, a[1]);
				p = q + fl;
			}
			sputs(&o, p);
		}
	} else if (!strcmp(name, "patsubst") && n == 3) {
		x = strip_ws(a[0]);
		y = strip_ws(a[1]);
		z = patsubst(x, y, a[2]);
		sputs(&o, z);
		free(x);
		free(y);
		free(z);
	} else if (!strcmp(name, "strip")) {
		x = strip_ws(a[0]);
		sputs(&o, x);
		free(x);
	} else if (!strcmp(name, "findstring") && n == 2) {
		if (strstr(a[1], a[0]))
			sputs(&o, a[0]);
	} else if ((!strcmp(name, "filter") || !strcmp(name, "filter-out")) && n == 2) {
		int np, keep = name[6] != '-', k;
		char **p = split(a[0], &np);
		w = split(a[1], &nw);
		for (i = 0; i < nw; i++) {
			int m = 0;
			for (k = 0; k < np && !m; k++)
				m = pat_match(p[k], w[i], NULL, NULL);
			if (m == keep) {
				if (o.len)
					sputc(&o, ' ');
				sputs(&o, w[i]);
			}
		}
		free_words(p, np);
		free_words(w, nw);
	} else if (!strcmp(name, "sort")) {
		w = split(a[0], &nw);
		qsort(w, nw, sizeof *w, cmp_str);
		for (i = 0; i < nw; i++) {
			if (i && !strcmp(w[i], w[i - 1]))
				continue;
			if (o.len)
				sputc(&o, ' ');
			sputs(&o, w[i]);
		}
		free_words(w, nw);
	} else if (!strcmp(name, "words")) {
		char buf[16];
		w = split(a[0], &nw);
		snprintf(buf, sizeof buf, "%d", nw);
		sputs(&o, buf);
		free_words(w, nw);
	} else if (!strcmp(name, "word") && n == 2) {
		long k = strtol(a[0], NULL, 10);
		if (k <= 0)
			fatal("first argument to 'word' function must be greater than 0");
		w = split(a[1], &nw);
		if (k <= nw)
			sputs(&o, w[k - 1]);
		free_words(w, nw);
	} else if (!strcmp(name, "wordlist") && n == 3) {
		long s = strtol(a[0], NULL, 10), e = strtol(a[1], NULL, 10);
		w = split(a[2], &nw);
		for (i = s - 1; i < e && i < nw; i++) {
			if (i < 0)
				continue;
			if (o.len)
				sputc(&o, ' ');
			sputs(&o, w[i]);
		}
		free_words(w, nw);
	} else if (!strcmp(name, "firstword") || !strcmp(name, "lastword")) {
		w = split(a[0], &nw);
		if (nw)
			sputs(&o, name[0] == 'f' ? w[0] : w[nw - 1]);
		free_words(w, nw);
	} else if (!strcmp(name, "dir")) {
		words_op(&o, a[0], 0, NULL);
	} else if (!strcmp(name, "notdir")) {
		words_op(&o, a[0], 1, NULL);
	} else if (!strcmp(name, "suffix")) {
		words_op(&o, a[0], 2, NULL);
	} else if (!strcmp(name, "basename")) {
		words_op(&o, a[0], 3, NULL);
	} else if (!strcmp(name, "addsuffix") && n == 2) {
		words_op(&o, a[1], 4, a[0]);
	} else if (!strcmp(name, "addprefix") && n == 2) {
		words_op(&o, a[1], 5, a[0]);
	} else if (!strcmp(name, "join") && n == 2) {
		int nb;
		char **b = split(a[1], &nb);
		w = split(a[0], &nw);
		for (i = 0; i < nw || i < nb; i++) {
			if (i)
				sputc(&o, ' ');
			if (i < nw)
				sputs(&o, w[i]);
			if (i < nb)
				sputs(&o, b[i]);
		}
		free_words(w, nw);
		free_words(b, nb);
	} else if (!strcmp(name, "wildcard")) {
		w = split(a[0], &nw);
		for (i = 0; i < nw; i++) {
			glob_t g;
			size_t k;
			if (glob(w[i], 0, NULL, &g))
				continue;
			for (k = 0; k < g.gl_pathc; k++) {
				if (o.len)
					sputc(&o, ' ');
				sputs(&o, g.gl_pathv[k]);
			}
			globfree(&g);
		}
		free_words(w, nw);
	} else if (!strcmp(name, "realpath") || !strcmp(name, "abspath")) {
		w = split(a[0], &nw);
		for (i = 0; i < nw; i++) {
			char *r = name[0] == 'r' ? realpath(w[i], NULL) : abspath(w[i]);
			if (!r)
				continue;
			if (o.len)
				sputc(&o, ' ');
			sputs(&o, r);
			free(r);
		}
		free_words(w, nw);
	} else {
		char msg[128];
		snprintf(msg, sizeof msg, "unterminated call to function '%s': missing ')'", name);
		free_words(a, n);
		fatal(msg);
	}
	free_words(a, n);
	return stake(&o);
}

static const char *funcs[] = { "subst", "patsubst", "strip", "findstring", "filter", "filter-out", "sort", "word", "words",
	"wordlist", "firstword", "lastword", "dir", "notdir", "suffix", "basename", "addsuffix", "addprefix", "join", "wildcard",
	"realpath", "abspath", "if", "or", "and", "foreach", "call", "value", "eval", "shell", "info", "warning", "error",
	"origin", "flavor", NULL };

static char *var_value(const char *name)
{
	struct var *v = var_get(name);
	char *r;
	if (!v)
		return xstrdup("");
	if (!v->recursive)
		return xstrdup(v->value);
	if (v->busy) {
		char msg[300];
		snprintf(msg, sizeof msg, "Recursive variable '%s' references itself (eventually)", name);
		fatal_at(v->file, v->line, msg);
	}
	v->busy = 1;
	r = expand(v->value);
	v = var_get(name);
	if (v)
		v->busy = 0;
	return r;
}

static void expand_ref(struct str *o, const char *ref)
{
	const char *p = ref, *colon, *eq;
	int i, depth = 0;
	char *name, *val;
	for (i = 0; funcs[i]; i++) {
		size_t l = strlen(funcs[i]);
		if (!strncmp(ref, funcs[i], l) && (is_space(ref[l]))) {
			const char *args = ref + l;
			while (is_space(*args))
				args++;
			val = call_func(funcs[i], args);
			sputs(o, val);
			free(val);
			return;
		}
	}
	colon = NULL;
	for (; *p; p++) {
		if (*p == '(' || *p == '{')
			depth++;
		else if (*p == ')' || *p == '}')
			depth--;
		else if (*p == ':' && !depth) {
			colon = p;
			break;
		}
	}
	if (colon && (eq = strchr(colon, '='))) {
		char *pat, *rep, *text;
		char *raw = xstrndup(ref, colon - ref);
		name = expand(raw);
		free(raw);
		raw = xstrndup(colon + 1, eq - colon - 1);
		pat = expand(raw);
		free(raw);
		rep = expand(eq + 1);
		val = var_value(name);
		if (!strchr(pat, '%')) {
			char *p2 = xmalloc(strlen(pat) + 2), *r2 = xmalloc(strlen(rep) + 2);
			sprintf(p2, "%%%s", pat);
			sprintf(r2, "%%%s", rep);
			free(pat);
			free(rep);
			pat = p2;
			rep = r2;
		}
		text = patsubst(pat, rep, val);
		sputs(o, text);
		free(text);
		free(val);
		free(pat);
		free(rep);
		free(name);
		return;
	}
	name = expand(ref);
	if (strlen(name) == 2 && (name[1] == 'D' || name[1] == 'F') && strchr("@<^?*+|%", name[0])) {
		char base[2] = { name[0], 0 };
		int n, k;
		char **w;
		val = var_value(base);
		w = split(val, &n);
		for (k = 0; k < n; k++) {
			char *sl = strrchr(w[k], '/');
			if (k)
				sputc(o, ' ');
			if (name[1] == 'F')
				sputs(o, sl ? sl + 1 : w[k]);
			else if (!sl)
				sputc(o, '.');
			else
				sput(o, w[k], sl == w[k] ? 1 : (size_t)(sl - w[k]));
		}
		free_words(w, n);
		free(val);
		free(name);
		return;
	}
	val = var_value(name);
	sputs(o, val);
	free(val);
	free(name);
}

static char *expand(const char *s)
{
	struct str o = { 0 };
	sputs(&o, "");
	while (*s) {
		const char *d = strchr(s, '$');
		if (!d) {
			sputs(&o, s);
			break;
		}
		sput(&o, s, d - s);
		s = d + 1;
		if (!*s)
			break;
		if (*s == '$') {
			sputc(&o, '$');
			s++;
		} else if (*s == '(' || *s == '{') {
			const char *e = find_close(s + 1, *s);
			char *ref;
			if (!e)
				fatal("unterminated variable reference");
			ref = xstrndup(s + 1, e - s - 1);
			expand_ref(&o, ref);
			free(ref);
			s = e + 1;
		} else {
			char name[2] = { *s, 0 };
			char *v = var_value(name);
			sputs(&o, v);
			free(v);
			s++;
		}
	}
	return stake(&o);
}

static char **build_env(void)
{
	extern char **environ;
	char **env;
	int n = 0, i, k;
	struct var *v;
	for (i = 0; environ[i]; i++)
		n++;
	for (i = 0; i < HSIZE; i++)
		for (v = vars[i]; v; v = v->next)
			n++;
	env = xmalloc((n + 2) * sizeof *env);
	n = 0;
	for (i = 0; environ[i]; i++) {
		char *eq = strchr(environ[i], '=');
		char *nm = eq ? xstrndup(environ[i], eq - environ[i]) : xstrdup(environ[i]);
		v = var_get(nm);
		free(nm);
		if (v && (v->origin == O_ENV || v->export || export_all || v->origin == O_CMDLINE))
			continue;
		if (v && v->export < 0)
			continue;
		env[n++] = environ[i];
	}
	for (i = 0; i < HSIZE; i++)
		for (v = vars[i]; v; v = v->next) {
			char *val, *e;
			int ok = v->export > 0 || v->origin == O_ENV || v->origin == O_CMDLINE ||
				 (export_all && v->export >= 0 && v->origin != O_DEFAULT && v->origin != O_AUTO);
			if (!ok || v->export < 0)
				continue;
			for (k = 0; v->name[k]; k++)
				if (!((v->name[k] >= 'a' && v->name[k] <= 'z') || (v->name[k] >= 'A' && v->name[k] <= 'Z') ||
				      (v->name[k] >= '0' && v->name[k] <= '9') || v->name[k] == '_'))
					break;
			if (v->name[k])
				continue;
			if (!strcmp(v->name, "MAKELEVEL")) {
				char lv[16];
				snprintf(lv, sizeof lv, "%d", level + 1);
				val = xstrdup(lv);
			} else {
				val = v->recursive ? expand(v->value) : xstrdup(v->value);
			}
			e = xmalloc(strlen(v->name) + strlen(val) + 2);
			sprintf(e, "%s=%s", v->name, val);
			free(val);
			env[n++] = e;
		}
	env[n] = NULL;
	return env;
}

static char *shell_path(void)
{
	char *s = var_value("SHELL");
	if (!*s) {
		free(s);
		s = xstrdup("/bin/sh");
	}
	return s;
}

static char *run_shell(const char *cmd, int *status)
{
	struct str o = { 0 };
	int fd[2], st;
	pid_t pid;
	char buf[4096], *sh;
	ssize_t n;
	*status = 127;
	if (pipe(fd) < 0)
		return xstrdup("");
	sh = shell_path();
	fflush(stdout);
	pid = fork();
	if (pid == 0) {
		char *argv[] = { sh, "-c", (char *)cmd, NULL };
		close(fd[0]);
		if (fd[1] != 1) {
			dup2(fd[1], 1);
			close(fd[1]);
		}
		execve(sh, argv, build_env());
		dprintf(2, "make: %s: %s\n", sh, strerror(errno));
		_exit(127);
	}
	close(fd[1]);
	while ((n = read(fd[0], buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		sput(&o, buf, n);
	}
	close(fd[0]);
	free(sh);
	if (pid > 0) {
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		*status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
	}
	if (!o.s)
		return xstrdup("");
	while (o.len && o.s[o.len - 1] == '\n')
		o.s[--o.len] = 0;
	{
		size_t i, w = 0;
		for (i = 0; i < o.len; i++) {
			if (o.s[i] == '\r' && o.s[i + 1] == '\n')
				continue;
			o.s[w++] = o.s[i] == '\n' ? ' ' : o.s[i];
		}
		o.s[w] = 0;
		o.len = w;
	}
	return stake(&o);
}

struct reader {
	const char *p;
	int lineno;
};

static struct str raw_line;

static int read_line(struct reader *r, struct str *out, int *first_line, int recipe_ctx)
{
	int got = 0, recipe;
	out->len = 0;
	if (out->s)
		out->s[0] = 0;
	raw_line.len = 0;
	sputs(&raw_line, "");
	if (!*r->p)
		return 0;
	*first_line = r->lineno + 1;
	recipe = recipe_ctx && r->p[0] == '\t';
	for (;;) {
		const char *e = strchr(r->p, '\n');
		size_t n = e ? (size_t)(e - r->p) : strlen(r->p);
		size_t bs = 0;
		r->lineno++;
		while (bs < n && r->p[n - 1 - bs] == '\\')
			bs++;
		got = 1;
		sput(&raw_line, r->p, n);
		if (bs % 2) {
			sputc(&raw_line, '\n');
			if (recipe) {
				sput(out, r->p, n);
				sputc(out, '\n');
			} else {
				sput(out, r->p, n - 1);
				while (out->len && is_space(out->s[out->len - 1]))
					out->len--;
				sputc(out, ' ');
			}
			r->p += n + (e ? 1 : 0);
			if (!e)
				break;
			if (!recipe)
				while (*r->p == ' ' || *r->p == '\t')
					r->p++;
			else if (*r->p == '\t')
				r->p++;
			continue;
		}
		sput(out, r->p, n);
		r->p += n + (e ? 1 : 0);
		break;
	}
	if (!out->s)
		sputs(out, "");
	return got;
}

static void strip_comment(char *s)
{
	char *p;
	for (p = s; *p; p++) {
		if (*p == '\\' && p[1] == '#') {
			memmove(p, p + 1, strlen(p));
			continue;
		}
		if (*p == '#') {
			*p = 0;
			break;
		}
	}
}

static char *trim(char *s)
{
	char *e;
	while (is_space(*s))
		s++;
	e = s + strlen(s);
	while (e > s && is_space(e[-1]))
		*--e = 0;
	return s;
}

static void assign(const char *name, const char *op, const char *value, int origin)
{
	struct var *v;
	char *x;
	if (!*name)
		fatal("empty variable name");
	v = var_get(name);
	if (v && v->origin > origin && v->origin != O_AUTO && !(v->origin == O_ENV && origin == O_FILE))
		return;
	if (v && v->origin == O_ENV_OVERRIDE && origin == O_FILE)
		return;
	if (!strcmp(op, "?=")) {
		if (v)
			return;
		var_set(name, value, 1, origin);
	} else if (!strcmp(op, ":=") || !strcmp(op, "::=")) {
		x = expand(value);
		var_set(name, x, 0, origin);
		free(x);
	} else if (!strcmp(op, "+=")) {
		if (!v) {
			var_set(name, value, 1, origin);
		} else {
			struct str o = { 0 };
			int rec = v->recursive;
			sputs(&o, v->value);
			if (*v->value && *value)
				sputc(&o, ' ');
			if (rec) {
				sputs(&o, value);
			} else {
				x = expand(value);
				sputs(&o, x);
				free(x);
			}
			var_set(name, o.s ? o.s : "", rec, origin > v->origin ? origin : v->origin);
			free(o.s);
		}
	} else if (!strcmp(op, "!=")) {
		int st;
		char *cmd = expand(value);
		x = run_shell(cmd, &st);
		var_set(name, x, 0, origin);
		free(x);
		free(cmd);
	} else {
		var_set(name, value, 1, origin);
	}
}

static const char *find_assign(const char *s, const char **op_start, int *oplen)
{
	int depth = 0;
	const char *p;
	for (p = s; *p; p++) {
		if (*p == '(' || *p == '{')
			depth++;
		else if (*p == ')' || *p == '}')
			depth--;
		if (depth)
			continue;
		if (*p == '=') {
			if (p > s && (p[-1] == '+' || p[-1] == '?' || p[-1] == '!')) {
				*op_start = p - 1;
				*oplen = 2;
			} else {
				*op_start = p;
				*oplen = 1;
			}
			return p;
		}
		if (*p == ':') {
			if (p[1] == '=') {
				*op_start = p;
				*oplen = 2;
				return p + 1;
			}
			if (p[1] == ':' && p[2] == '=') {
				*op_start = p;
				*oplen = 3;
				return p + 2;
			}
			return NULL;
		}
	}
	return NULL;
}

static int do_assign_line(char *line, int origin, int export)
{
	const char *op, *eq;
	int oplen;
	char *name, *value, opbuf[4], *x;
	eq = find_assign(line, &op, &oplen);
	if (!eq)
		return 0;
	memcpy(opbuf, op, oplen);
	opbuf[oplen] = 0;
	name = xstrndup(line, op - line);
	value = (char *)eq + 1;
	while (*value == ' ' || *value == '\t')
		value++;
	x = expand(trim(name));
	{
		char *nm = strip_ws(x);
		struct var *v;
		assign(nm, opbuf, value, origin);
		if (export && (v = var_get(nm)))
			v->export = 1;
		free(nm);
	}
	free(x);
	free(name);
	return 1;
}

static void add_recipe(struct line **rec, int *n, const char *text, const char *file, int lineno)
{
	*rec = xrealloc(*rec, (*n + 1) * sizeof **rec);
	(*rec)[*n].text = xstrdup(text);
	(*rec)[*n].file = xstrdup(file);
	(*rec)[*n].lineno = lineno;
	(*n)++;
}

static void push_word(char ***v, int *n, const char *w)
{
	int i;
	for (i = 0; i < *n; i++)
		if (!strcmp((*v)[i], w))
			return;
	*v = xrealloc(*v, (*n + 2) * sizeof **v);
	(*v)[(*n)++] = xstrdup(w);
	(*v)[*n] = NULL;
}

struct cur_rule {
	struct target **tgts;
	int ntgts, gen;
	struct rule *pat;
	int active;
};

static void warn_override(struct target *t, const char *file, int line)
{
	fflush(stdout);
	dprintf(2, "%s:%d: warning: overriding recipe for target '%s'\n", file, line, t->name);
	dprintf(2, "%s:%d: warning: ignoring old recipe for target '%s'\n", t->recipe[0].file, t->recipe[0].lineno, t->name);
}

static void add_target_recipe(struct target *t, int gen, const char *text, const char *file, int lineno)
{
	if (t->nrecipe && t->recipe_gen != gen) {
		warn_override(t, file, lineno);
		t->nrecipe = 0;
		t->recipe = NULL;
	}
	t->recipe_gen = gen;
	add_recipe(&t->recipe, &t->nrecipe, text, file, lineno);
}

static void special(const char *name, char **pre, int npre)
{
	int i;
	if (!strcmp(name, ".PHONY")) {
		for (i = 0; i < npre; i++)
			tgt_get(pre[i], 1)->phony = 1;
	} else if (!strcmp(name, ".SILENT")) {
		if (!npre)
			silent_all = 1;
		for (i = 0; i < npre; i++)
			tgt_get(pre[i], 1)->silent = 1;
	} else if (!strcmp(name, ".IGNORE")) {
		if (!npre)
			ignore_all = 1;
	} else if (!strcmp(name, ".EXPORT_ALL_VARIABLES")) {
		export_all = 1;
	}
}

static int is_special(const char *s)
{
	static const char *sp[] = { ".PHONY", ".SILENT", ".IGNORE", ".EXPORT_ALL_VARIABLES", ".SUFFIXES", ".DEFAULT",
		".PRECIOUS", ".INTERMEDIATE", ".SECONDARY", ".DELETE_ON_ERROR", ".NOTPARALLEL", ".ONESHELL", ".POSIX",
		".SECONDEXPANSION", ".LOW_RESOLUTION_TIME", ".NOTINTERMEDIATE", NULL };
	int i;
	for (i = 0; sp[i]; i++)
		if (!strcmp(sp[i], s))
			return 1;
	return 0;
}

static char *raw_recipe(char *raw, char *fallback)
{
	int depth = 0, colon = 0;
	char *p;
	for (p = raw; *p; p++) {
		if (*p == '(' || *p == '{')
			depth++;
		else if (*p == ')' || *p == '}')
			depth--;
		else if (!depth && *p == ':')
			colon = 1;
		else if (!depth && colon && *p == ';') {
			p++;
			while (*p == ' ' || *p == '\t')
				p++;
			return p;
		}
	}
	return trim(fallback);
}

static void parse_rule(char *line, char *raw, const char *file, int lineno, struct cur_rule *cr)
{
	char *colon = NULL, *semi = NULL, *rest, *tpart, *ppart, *x, *order = NULL, *spat = NULL;
	int depth = 0, nt, np, no, i, dbl = 0;
	char **tw, **pw, **ow;
	char *p;
	for (p = line; *p; p++) {
		if (*p == '(' || *p == '{')
			depth++;
		else if (*p == ')' || *p == '}')
			depth--;
		else if (*p == ':' && !depth) {
			colon = p;
			break;
		}
	}
	if (!colon) {
		x = expand(line);
		p = trim(x);
		if (*p) {
			free(x);
			cur_line = lineno;
			cur_file = file;
			fatal("missing separator");
		}
		free(x);
		return;
	}
	if (colon[1] == ':') {
		dbl = 1;
	}
	tpart = xstrndup(line, colon - line);
	rest = colon + 1 + dbl;
	depth = 0;
	for (p = rest; *p; p++) {
		if (*p == '(' || *p == '{')
			depth++;
		else if (*p == ')' || *p == '}')
			depth--;
		else if (*p == ';' && !depth) {
			semi = p;
			break;
		}
	}
	ppart = semi ? xstrndup(rest, semi - rest) : xstrdup(rest);
	{
		const char *op;
		int oplen;
		if (find_assign(ppart, &op, &oplen)) {
			char *tx = expand(tpart);
			tw = split(tx, &nt);
			free(tx);
			for (i = 0; i < nt; i++) {
				struct target *t = tgt_get(tw[i], 1);
				const char *eq;
				struct tvar *tv = xmalloc(sizeof *tv), **tail;
				char *nm, *val;
				char *full = semi ? xstrdup(rest) : xstrdup(ppart);
				char *ex;
				int ol;
				eq = find_assign(full, &op, &ol);
				nm = xstrndup(full, op - full);
				ex = expand(trim(nm));
				tv->name = strip_ws(ex);
				free(ex);
				free(nm);
				val = (char *)eq + 1;
				while (*val == ' ' || *val == '\t')
					val++;
				tv->value = xstrdup(val);
				tv->op = op[0] == '+' ? 1 : op[0] == ':' ? 2 : op[0] == '?' ? 3 : 0;
				tv->next = NULL;
				for (tail = &t->vars; *tail; tail = &(*tail)->next)
					;
				*tail = tv;
				free(full);
			}
			free_words(tw, nt);
			free(tpart);
			free(ppart);
			cr->active = 0;
			return;
		}
	}
	x = expand(tpart);
	tw = split(x, &nt);
	free(x);
	{
		char *c2 = NULL;
		depth = 0;
		for (p = ppart; *p; p++) {
			if (*p == '(' || *p == '{')
				depth++;
			else if (*p == ')' || *p == '}')
				depth--;
			else if (*p == ':' && !depth) {
				c2 = p;
				break;
			}
		}
		if (c2) {
			char *sx;
			*c2 = 0;
			sx = expand(ppart);
			spat = strip_ws(sx);
			free(sx);
			memmove(ppart, c2 + 1, strlen(c2 + 1) + 1);
		}
	}
	p = strchr(ppart, '|');
	if (p) {
		*p = 0;
		order = p + 1;
	}
	x = expand(ppart);
	pw = split(x, &np);
	free(x);
	if (order) {
		x = expand(order);
		ow = split(x, &no);
		free(x);
	} else {
		ow = split("", &no);
	}
	static int gen;
	cr->ntgts = 0;
	cr->pat = NULL;
	cr->active = 1;
	cr->gen = ++gen;
	free(cr->tgts);
	cr->tgts = NULL;
	if (!nt) {
		cr->active = 0;
		goto out;
	}
	if (!spat && strchr(tw[0], '%')) {
		struct rule *r = xmalloc(sizeof *r);
		memset(r, 0, sizeof *r);
		r->targets = tw;
		r->ntargets = nt;
		r->prereqs = pw;
		r->nprereqs = np;
		r->order = ow;
		r->norder = no;
		*pattern_tail = r;
		pattern_tail = &r->next;
		cr->pat = r;
		if (semi)
			add_recipe(&r->recipe, &r->nrecipe, raw_recipe(raw, semi + 1), file, lineno);
		free(tpart);
		free(ppart);
		free(spat);
		return;
	}
	cr->tgts = xmalloc(nt * sizeof *cr->tgts);
	for (i = 0; i < nt; i++) {
		struct target *t = tgt_get(tw[i], 1);
		int k;
		t->explicit_mention = 1;
		if (is_special(tw[i])) {
			special(tw[i], pw, np);
			continue;
		}
		if (!default_goal && tw[i][0] != '.' && !strchr(tw[i], '%'))
			default_goal = xstrdup(tw[i]);
		else if (!default_goal && tw[i][0] == '.' && strchr(tw[i], '/'))
			default_goal = xstrdup(tw[i]);
		if (spat) {
			const char *stem;
			size_t sl;
			if (!pat_match(spat, tw[i], &stem, &sl)) {
				fflush(stdout);
				dprintf(2, "%s:%d: target '%s' doesn't match the target pattern\n", file, lineno, tw[i]);
				continue;
			}
			free(t->stem);
			t->stem = xstrndup(stem, sl);
			for (k = 0; k < np; k++) {
				struct str o = { 0 };
				pat_subst(&o, pw[k], stem, sl);
				push_word(&t->prereqs, &t->nprereqs, o.s);
				tgt_get(o.s, 1)->explicit_mention = 1;
				free(o.s);
			}
			for (k = 0; k < no; k++) {
				struct str o = { 0 };
				pat_subst(&o, ow[k], stem, sl);
				push_word(&t->order, &t->norder, o.s);
				free(o.s);
			}
		} else {
			for (k = 0; k < np; k++) {
				push_word(&t->prereqs, &t->nprereqs, pw[k]);
				tgt_get(pw[k], 1)->explicit_mention = 1;
			}
			for (k = 0; k < no; k++)
				push_word(&t->order, &t->norder, ow[k]);
		}
		t->has_rule = 1;
		cr->tgts[cr->ntgts++] = t;
		if (semi)
			add_target_recipe(t, cr->gen, raw_recipe(raw, semi + 1), file, lineno);
	}
	if (!cr->ntgts)
		cr->active = 0;
out:
	free_words(tw, nt);
	free_words(pw, np);
	free_words(ow, no);
	free(tpart);
	free(ppart);
	free(spat);
}

static int read_file(const char *name, char **out)
{
	struct str b = { 0 };
	char buf[8192];
	ssize_t n;
	int fd = strcmp(name, "-") ? open(name, O_RDONLY | O_CLOEXEC) : 0;
	if (fd < 0)
		return -1;
	while ((n = read(fd, buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (fd)
				close(fd);
			free(b.s);
			return -1;
		}
		sput(&b, buf, n);
	}
	if (fd)
		close(fd);
	*out = b.s ? b.s : xstrdup("");
	return 0;
}

static void add_list(const char *var, const char *word)
{
	struct var *v = var_get(var);
	struct str o = { 0 };
	if (v && *v->value) {
		sputs(&o, v->value);
		sputc(&o, ' ');
	}
	sputs(&o, word);
	var_set(var, o.s, 0, O_FILE);
	free(o.s);
}

static void include_file(const char *name, int optional)
{
	char *text;
	const char *sf = cur_file;
	int sl = cur_line;
	if (read_file(name, &text) < 0) {
		if (optional)
			return;
		fflush(stdout);
		dprintf(2, "%s:%d: %s: %s\n", cur_file, cur_line, name, strerror(errno));
		dprintf(2, "%s: *** No rule to make target '%s'.  Stop.\n", prog(), name);
		exit(2);
	}
	add_list("MAKEFILE_LIST", name);
	parse_text(text, xstrdup(name));
	free(text);
	cur_file = sf;
	cur_line = sl;
}

struct cond {
	int active, seen, parent;
};

static int eval_cond(char *kw, char *arg)
{
	if (!strcmp(kw, "ifdef") || !strcmp(kw, "ifndef")) {
		char *x = expand(arg), *n = strip_ws(x);
		struct var *v = var_get(n);
		int def = v && *v->value;
		free(x);
		free(n);
		return kw[2] == 'd' ? def : !def;
	} else {
		char *a, *b, *xa, *xb;
		int eq;
		arg = trim(arg);
		if (*arg == '(') {
			char *e = arg + strlen(arg) - 1;
			int depth = 0;
			char *c = NULL, *p;
			if (*e != ')')
				fatal("invalid syntax in conditional");
			*e = 0;
			for (p = arg + 1; *p; p++) {
				if (*p == '(' || *p == '{')
					depth++;
				else if (*p == ')' || *p == '}')
					depth--;
				else if (*p == ',' && !depth) {
					c = p;
					break;
				}
			}
			if (!c)
				fatal("invalid syntax in conditional");
			*c = 0;
			a = arg + 1;
			b = c + 1;
			while (*b == ' ' || *b == '\t')
				b++;
			a = trim(a);
			{
				char *t = b + strlen(b);
				while (t > b && is_space(t[-1]))
					*--t = 0;
			}
		} else {
			char q = *arg, *e;
			if (q != '"' && q != '\'')
				fatal("invalid syntax in conditional");
			a = arg + 1;
			e = strchr(a, q);
			if (!e)
				fatal("invalid syntax in conditional");
			*e = 0;
			b = trim(e + 1);
			q = *b;
			if (q != '"' && q != '\'')
				fatal("invalid syntax in conditional");
			b++;
			e = strchr(b, q);
			if (!e)
				fatal("invalid syntax in conditional");
			*e = 0;
		}
		xa = expand(a);
		xb = expand(b);
		eq = !strcmp(xa, xb);
		free(xa);
		free(xb);
		return kw[2] == 'e' ? eq : !eq;
	}
}

static int word_is(const char *s, const char *w)
{
	size_t n = strlen(w);
	return !strncmp(s, w, n) && (!s[n] || is_space(s[n]) || (s[n] == '(' && w[0] == 'i'));
}

static void parse_text(const char *text, const char *file)
{
	struct reader r = { text, 0 };
	struct str ln = { 0 }, rawcopy = { 0 };
	struct cur_rule cr = { 0 };
	struct cond conds[64];
	int nconds = 0, first;
	const char *saved_file = cur_file;
	int saved_line = cur_line;
	while (read_line(&r, &ln, &first, cr.active)) {
		char *line = ln.s, *s;
		rawcopy.len = 0;
		sputs(&rawcopy, raw_line.s);
		int active = !nconds || conds[nconds - 1].active;
		cur_file = file;
		cur_line = first;
		if (line[0] == '\t' && cr.active) {
			if (!active)
				continue;
			if (cr.pat)
				add_recipe(&cr.pat->recipe, &cr.pat->nrecipe, line + 1, file, first);
			else {
				int i;
				for (i = 0; i < cr.ntgts; i++)
					add_target_recipe(cr.tgts[i], cr.gen, line + 1, file, first);
			}
			continue;
		}
		s = line;
		while (*s == ' ' || *s == '\t')
			s++;
		if (word_is(s, "ifeq") || word_is(s, "ifneq") || word_is(s, "ifdef") || word_is(s, "ifndef")) {
			char kw[8];
			int k = 0, v = 0;
			strip_comment(s);
			while (s[k] && !is_space(s[k]) && s[k] != '(' && k < 7) {
				kw[k] = s[k];
				k++;
			}
			kw[k] = 0;
			if (nconds == 64)
				fatal("too many nested conditionals");
			if (active)
				v = eval_cond(kw, s + k);
			conds[nconds].parent = active;
			conds[nconds].active = active && v;
			conds[nconds].seen = v;
			nconds++;
			continue;
		}
		if (word_is(s, "else")) {
			char *rest;
			if (!nconds)
				fatal("extraneous 'else'");
			strip_comment(s);
			rest = trim(s + 4);
			if (*rest && (word_is(rest, "ifeq") || word_is(rest, "ifneq") || word_is(rest, "ifdef") || word_is(rest, "ifndef"))) {
				char kw[8];
				int k = 0, v = 0;
				while (rest[k] && !is_space(rest[k]) && rest[k] != '(' && k < 7) {
					kw[k] = rest[k];
					k++;
				}
				kw[k] = 0;
				if (conds[nconds - 1].parent && !conds[nconds - 1].seen)
					v = eval_cond(kw, rest + k);
				conds[nconds - 1].active = conds[nconds - 1].parent && !conds[nconds - 1].seen && v;
				if (v)
					conds[nconds - 1].seen = 1;
			} else {
				conds[nconds - 1].active = conds[nconds - 1].parent && !conds[nconds - 1].seen;
				conds[nconds - 1].seen = 1;
			}
			continue;
		}
		if (word_is(s, "endif")) {
			if (!nconds)
				fatal("extraneous 'endif'");
			nconds--;
			continue;
		}
		if (!active) {
			if (word_is(s, "define")) {
				struct str tmp = { 0 };
				int depth = 1, f2;
				while (read_line(&r, &tmp, &f2, 0)) {
					char *t = trim(tmp.s);
					if (word_is(t, "define"))
						depth++;
					else if (word_is(t, "endef") && !--depth)
						break;
				}
				free(tmp.s);
			}
			continue;
		}
		if (word_is(s, "define") || ((word_is(s, "override") || word_is(s, "export")) && word_is(trim(s + (s[0] == 'o' ? 8 : 6)), "define"))) {
			struct str body = { 0 };
			struct str tmp = { 0 };
			int depth = 1, f2, origin = O_FILE, exp = 0;
			char *name, *op = "=", *e;
			if (s[0] == 'o') {
				origin = O_OVERRIDE;
				s = trim(s + 8);
			} else if (s[0] == 'e' && s[1] == 'x') {
				exp = 1;
				s = trim(s + 6);
			}
			name = trim(s + 6);
			strip_comment(name);
			name = trim(name);
			e = name + strlen(name);
			if (e > name && e[-1] == '=') {
				if (e - 1 > name && (e[-2] == ':' || e[-2] == '+' || e[-2] == '?' || e[-2] == '!')) {
					op = e[-2] == ':' ? (e - 2 > name && e[-3] == ':' ? "::=" : ":=") : e[-2] == '+' ? "+=" : e[-2] == '?' ? "?=" : "!=";
					e[-strlen(op)] = 0;
				} else {
					e[-1] = 0;
				}
				name = trim(name);
			}
			name = xstrdup(name);
			while (read_line(&r, &tmp, &f2, 0)) {
				char *t = tmp.s;
				while (*t == ' ' || *t == '\t')
					t++;
				if (word_is(t, "define"))
					depth++;
				else if (word_is(t, "endef") && !--depth)
					break;
				if (body.s)
					sputc(&body, '\n');
				sputs(&body, tmp.s);
			}
			if (depth)
				fatal("missing 'endef', unterminated 'define'");
			{
				char *x = expand(name), *nm = strip_ws(x);
				struct var *v;
				assign(nm, op, body.s ? body.s : "", origin);
				if (exp && (v = var_get(nm)))
					v->export = 1;
				free(nm);
				free(x);
			}
			free(name);
			free(body.s);
			free(tmp.s);
			cr.active = 0;
			continue;
		}
		strip_comment(s);
		while (is_space(*s))
			s++;
		{
			char *t = s;
			while (is_space(*t))
				t++;
			if (!*t)
				continue;
		}
		if (word_is(s, "include") || word_is(s, "-include") || word_is(s, "sinclude")) {
			int opt = s[0] != 'i';
			char *x = expand(s + (s[0] == '-' ? 8 : 7) + (s[0] == 's' ? 1 : 0));
			int n, i;
			char **w = split(x, &n);
			for (i = 0; i < n; i++)
				include_file(w[i], opt);
			free_words(w, n);
			free(x);
			cr.active = 0;
			continue;
		}
		if (word_is(s, "override")) {
			char *o = s + 8;
			while (is_space(*o))
				o++;
			if (!do_assign_line(o, O_OVERRIDE, 0))
				fatal("missing separator");
			cr.active = 0;
			continue;
		}
		if (word_is(s, "export") || word_is(s, "unexport")) {
			int un = s[0] == 'u';
			char *rest = s + (un ? 8 : 6);
			while (is_space(*rest))
				rest++;
			if (!*rest) {
				export_all = !un;
			} else if (un || !do_assign_line(rest, O_FILE, 1)) {
				char *x = expand(rest);
				int n, i;
				char **w = split(x, &n);
				for (i = 0; i < n; i++) {
					struct var *v = var_get(w[i]);
					if (!v)
						v = var_set(w[i], "", 1, O_FILE);
					v->export = un ? -1 : 1;
				}
				free_words(w, n);
				free(x);
			}
			cr.active = 0;
			continue;
		}
		if (word_is(s, "vpath") || word_is(s, "undefine")) {
			if (s[0] == 'u') {
				char *x = expand(trim(s + 8)), *nm = strip_ws(x);
				var_del(nm);
				free(nm);
				free(x);
			}
			continue;
		}
		if (do_assign_line(s, O_FILE, 0)) {
			cr.active = 0;
			continue;
		}
		if (line[0] == '\t' && !cr.active) {
			char *x = expand(s);
			if (*trim(x))
				fatal("recipe commences before first target");
			free(x);
			continue;
		}
		parse_rule(s, rawcopy.s, file, first, &cr);
	}
	if (nconds)
		fatal_at(file, r.lineno + 1, "missing 'endif'");
	free(cr.tgts);
	free(ln.s);
	free(rawcopy.s);
	cur_file = saved_file;
	cur_line = saved_line;
}

static long long file_mtime(const char *name)
{
	struct stat st;
	if (stat(name, &st) < 0)
		return -1;
	return (long long)st.st_mtime * 1000000000LL + (long long)st.st_mtime_nsec;
}

static void add_builtin(const char *target, const char *prereq, const char *recipe)
{
	struct rule *r = xmalloc(sizeof *r), **tail;
	int n;
	memset(r, 0, sizeof *r);
	r->targets = split(target, &n);
	r->ntargets = n;
	r->prereqs = split(prereq, &n);
	r->nprereqs = n;
	r->order = split("", &r->norder);
	add_recipe(&r->recipe, &r->nrecipe, recipe, "", 0);
	for (tail = &builtins; *tail; tail = &(*tail)->next)
		;
	*tail = r;
}

static void builtin_defaults(void)
{
	static const char *defs[][2] = {
		{ "CC", "cc" }, { "CXX", "c++" }, { "CPP", "$(CC) -E" }, { "AR", "ar" }, { "ARFLAGS", "rv" }, { "AS", "as" },
		{ "RM", "rm -f" }, { "LEX", "lex" }, { "YACC", "yacc" },
		{ "COMPILE.c", "$(CC) $(CFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c" },
		{ "LINK.c", "$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)" },
		{ "LINK.o", "$(CC) $(LDFLAGS) $(TARGET_ARCH)" },
		{ "COMPILE.S", "$(CC) $(ASFLAGS) $(CPPFLAGS) $(TARGET_MACH) -c" },
		{ "COMPILE.s", "$(AS) $(ASFLAGS) $(TARGET_MACH)" },
		{ "OUTPUT_OPTION", "-o $@" }, { NULL, NULL } };
	int i;
	for (i = 0; defs[i][0] && !opt_R; i++)
		var_set(defs[i][0], defs[i][1], 1, O_DEFAULT);
	if (opt_r)
		return;
	add_builtin("%.o", "%.c", "$(COMPILE.c) $(OUTPUT_OPTION) $<");
	add_builtin("%.o", "%.S", "$(COMPILE.S) -o $@ $<");
	add_builtin("%.o", "%.s", "$(COMPILE.s) -o $@ $<");
	add_builtin("%", "%.c", "$(LINK.c) $^ $(LOADLIBES) $(LDLIBS) -o $@");
	add_builtin("%", "%.o", "$(LINK.o) $^ $(LOADLIBES) $(LDLIBS) -o $@");
}

static int exists_or_target(const char *name)
{
	struct target *t = tgt_get(name, 0);
	if (t && (t->explicit_mention || t->has_rule))
		return 1;
	return file_mtime(name) >= 0;
}

static int find_pattern(struct target *t, struct rule *list, int builtin_list)
{
	struct rule *r;
	for (r = list; r; r = r->next) {
		int i, k;
		for (i = 0; i < r->ntargets; i++) {
			const char *stem;
			size_t sl;
			int ok = 1;
			char **pre = NULL;
			int npre = 0;
			if (!pat_match(r->targets[i], t->name, &stem, &sl))
				continue;
			if (!r->nrecipe && !builtin_list)
				continue;
			for (k = 0; k < r->nprereqs && ok; k++) {
				struct str o = { 0 };
				const char *slash = strrchr(t->name, '/');
				if (slash && !strchr(r->targets[i], '/') && strchr(r->prereqs[k], '%')) {
					size_t dl = slash - t->name + 1;
					const char *st2;
					size_t sl2;
					pat_match(r->targets[i], slash + 1, &st2, &sl2);
					sput(&o, t->name, dl);
					pat_subst(&o, r->prereqs[k], st2, sl2);
				} else {
					pat_subst(&o, r->prereqs[k], stem, sl);
				}
				if (!exists_or_target(o.s))
					ok = 0;
				else
					push_word(&pre, &npre, o.s);
				free(o.s);
			}
			if (!ok) {
				free_words(pre, npre);
				continue;
			}
			{
				char **all = NULL;
				int nall = 0;
				for (k = 0; k < npre; k++)
					push_word(&all, &nall, pre[k]);
				for (k = 0; k < t->nprereqs; k++)
					push_word(&all, &nall, t->prereqs[k]);
				free_words(pre, npre);
				if (t->prereqs)
					free_words(t->prereqs, t->nprereqs);
				t->prereqs = all;
				t->nprereqs = nall;
			}
			for (k = 0; k < r->norder; k++) {
				struct str o = { 0 };
				pat_subst(&o, r->order[k], stem, sl);
				push_word(&t->order, &t->norder, o.s);
				free(o.s);
			}
			free(t->stem);
			t->stem = xstrndup(stem, sl);
			t->recipe = r->recipe;
			t->nrecipe = r->nrecipe;
			return 1;
		}
	}
	return 0;
}

static void set_auto(struct target *t)
{
	struct str all = { 0 }, plus = { 0 }, newer = { 0 }, ord = { 0 };
	int i;
	char *dot;
	for (i = 0; i < t->nprereqs; i++) {
		struct target *p = tgt_get(t->prereqs[i], 0);
		if (all.len)
			sputc(&all, ' ');
		sputs(&all, t->prereqs[i]);
		if (plus.len)
			sputc(&plus, ' ');
		sputs(&plus, t->prereqs[i]);
		if (t->mtime < 0 || (p && (p->phony || p->mtime > t->mtime || p->mtime < 0)) || opt_B) {
			if (newer.len)
				sputc(&newer, ' ');
			sputs(&newer, t->prereqs[i]);
		}
	}
	for (i = 0; i < t->norder; i++) {
		if (ord.len)
			sputc(&ord, ' ');
		sputs(&ord, t->order[i]);
	}
	var_set("@", t->name, 0, O_AUTO);
	var_set("<", t->nprereqs ? t->prereqs[0] : "", 0, O_AUTO);
	var_set("^", all.s ? all.s : "", 0, O_AUTO);
	var_set("+", plus.s ? plus.s : "", 0, O_AUTO);
	var_set("?", newer.s ? newer.s : "", 0, O_AUTO);
	var_set("|", ord.s ? ord.s : "", 0, O_AUTO);
	if (t->stem) {
		var_set("*", t->stem, 0, O_AUTO);
	} else {
		char *b = xstrdup(t->name);
		dot = strrchr(b, '.');
		if (dot && !strchr(dot, '/'))
			*dot = 0;
		else
			*b = 0;
		var_set("*", b, 0, O_AUTO);
		free(b);
	}
	free(all.s);
	free(plus.s);
	free(newer.s);
	free(ord.s);
}

struct saved_var {
	char *name, *value;
	int recursive, origin, had;
};

static int apply_tvars(struct target *t, struct saved_var **out)
{
	struct tvar *tv;
	int n = 0;
	struct saved_var *s = NULL;
	for (tv = t->vars; tv; tv = tv->next) {
		struct var *v = var_get(tv->name);
		s = xrealloc(s, (n + 1) * sizeof *s);
		s[n].name = xstrdup(tv->name);
		s[n].had = v != NULL;
		s[n].value = v ? xstrdup(v->value) : NULL;
		s[n].recursive = v ? v->recursive : 0;
		s[n].origin = v ? v->origin : 0;
		n++;
		if (v && v->origin == O_CMDLINE)
			continue;
		if (tv->op == 1 && v) {
			struct str o = { 0 };
			sputs(&o, v->value);
			if (*v->value)
				sputc(&o, ' ');
			if (v->recursive) {
				sputs(&o, tv->value);
			} else {
				char *x = expand(tv->value);
				sputs(&o, x);
				free(x);
			}
			var_set(tv->name, o.s, v->recursive, O_AUTO)->origin = O_FILE;
			free(o.s);
		} else if (tv->op == 2) {
			char *x = expand(tv->value);
			var_set(tv->name, x, 0, O_AUTO)->origin = O_FILE;
			free(x);
		} else if (tv->op == 3 && v && v->origin != O_DEFAULT) {
		} else {
			var_set(tv->name, tv->value, 1, O_AUTO)->origin = O_FILE;
		}
	}
	*out = s;
	return n;
}

static void restore_tvars(struct saved_var *s, int n)
{
	int i;
	for (i = n - 1; i >= 0; i--) {
		if (s[i].had) {
			struct var *v = var_set(s[i].name, s[i].value, s[i].recursive, O_AUTO);
			v->origin = s[i].origin;
		} else {
			var_del(s[i].name);
		}
		free(s[i].name);
		free(s[i].value);
	}
	free(s);
}

static volatile sig_atomic_t got_sig;
static int sig_ignored[3];
static const int sigs[3] = { SIGINT, SIGTERM, SIGHUP };

static int run_cmd(struct target *t, struct line *l, char *cmd, int silent, int ignore, int force)
{
	char *sh;
	int st;
	pid_t pid;
	for (;;) {
		while (*cmd == ' ' || *cmd == '\t')
			cmd++;
		if (*cmd == '@')
			silent = 1;
		else if (*cmd == '-')
			ignore = 1;
		else if (*cmd == '+')
			force = 1;
		else
			break;
		cmd++;
	}
	{
		char *p = cmd;
		while (*p == ' ' || *p == '\t' || *p == '\n')
			p++;
		if (!*p)
			return 0;
	}
	if (opt_q && !force)
		return 0;
	if (!silent || (opt_n && !force)) {
		printf("%s\n", cmd);
		fflush(stdout);
	}
	commands_started++;
	if (opt_n && !force)
		return 0;
	sh = shell_path();
	fflush(stdout);
	pid = fork();
	if (pid < 0) {
		dprintf(2, "%s: fork: %s\n", prog(), strerror(errno));
		free(sh);
		return 2;
	}
	if (pid == 0) {
		char *flags = var_value(".SHELLFLAGS");
		char *argv[] = { sh, *flags ? flags : "-c", cmd, NULL };
		int k;
		for (k = 0; k < 3; k++)
			signal(sigs[k], sig_ignored[k] ? SIG_IGN : SIG_DFL);
		execve(sh, argv, build_env());
		dprintf(2, "make: %s: %s\n", sh, strerror(errno));
		_exit(127);
	}
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) {
			st = 127 << 8;
			break;
		}
	free(sh);
	if (got_sig) {
		struct stat sb;
		if (!t->phony && stat(t->name, &sb) == 0 && S_ISREG(sb.st_mode) && file_mtime(t->name) != t->mtime) {
			fflush(stdout);
			dprintf(2, "%s: *** Deleting file '%s'\n", prog(), t->name);
			unlink(t->name);
		}
		signal(got_sig, SIG_DFL);
		kill(getpid(), got_sig);
		exit(2);
	}
	if (WIFEXITED(st) && !WEXITSTATUS(st))
		return 0;
	fflush(stdout);
	{
		char where[512];
		if (*l->file)
			snprintf(where, sizeof where, "%s:%d: %s", l->file, l->lineno, t->name);
		else
			snprintf(where, sizeof where, "<builtin>: %s", t->name);
		if (WIFEXITED(st))
			dprintf(2, "%s: %s[%s] Error %d%s\n", prog(), ignore ? "" : "*** ", where, WEXITSTATUS(st), ignore ? " (ignored)" : "");
		else
			dprintf(2, "%s: %s[%s] %s%s\n", prog(), ignore ? "" : "*** ", where,
				WTERMSIG(st) == SIGSEGV ? "Segmentation fault" : WTERMSIG(st) == SIGKILL ? "Killed" : "Terminated",
				ignore ? " (ignored)" : "");
	}
	return ignore ? 0 : 1;
}

static int run_line(struct target *t, struct line *l)
{
	char *x, *cmd, *p;
	int silent = opt_s || silent_all || t->silent, ignore = opt_i || ignore_all, force = 0, ret = 0;
	cur_file = l->file;
	cur_line = l->lineno;
	x = expand(l->text);
	cmd = x;
	if (strstr(l->text, "$(MAKE)") || strstr(l->text, "${MAKE}"))
		force = 1;
	for (;;) {
		while (*cmd == ' ' || *cmd == '\t')
			cmd++;
		if (*cmd == '@')
			silent = 1;
		else if (*cmd == '-')
			ignore = 1;
		else if (*cmd == '+')
			force = 1;
		else
			break;
		cmd++;
	}
	for (;;) {
		for (p = cmd; *p; p++)
			if (*p == '\n' && (p == cmd || p[-1] != '\\'))
				break;
		if (*p) {
			*p = 0;
			ret = run_cmd(t, l, cmd, silent, ignore, force);
			if (ret)
				break;
			cmd = p + 1;
			continue;
		}
		ret = run_cmd(t, l, cmd, silent, ignore, force);
		break;
	}
	free(x);
	return ret;
}

static int build(const char *name, const char *parent, int depth)
{
	struct target *t = tgt_get(name, 1);
	int i, failed = 0, need = 0;
	struct saved_var *sv;
	int nsv;
	if (t->state == 2)
		return t->failed;
	if (t->state == 1) {
		fflush(stdout);
		dprintf(2, "%s: Circular %s <- %s dependency dropped.\n", prog(), parent ? parent : "", name);
		return 0;
	}
	if (depth > 400)
		return 0;
	t->state = 1;
	t->mtime = file_mtime(name);
	if (!t->nrecipe && !t->phony && !find_pattern(t, patterns, 0))
		find_pattern(t, builtins, 1);
	nsv = apply_tvars(t, &sv);
	for (i = 0; i < t->nprereqs; i++) {
		struct target *p;
		if (build(t->prereqs[i], name, depth + 1)) {
			failed = 1;
			if (!opt_k)
				break;
		}
		p = tgt_get(t->prereqs[i], 0);
		if (p && (p->phony || p->mtime < 0 || p->mtime > t->mtime))
			need = 1;
	}
	for (i = 0; i < t->norder && (!failed || opt_k); i++)
		if (build(t->order[i], name, depth + 1)) {
			failed = 1;
			if (!opt_k)
				break;
		}
	if (failed) {
		if (opt_k && parent == NULL) {
			fflush(stdout);
			dprintf(2, "%s: Target '%s' not remade because of errors.\n", prog(), name);
		}
		restore_tvars(sv, nsv);
		t->state = 2;
		t->failed = 1;
		return 1;
	}
	if (t->mtime < 0 && !t->nrecipe && !t->nprereqs && !t->has_rule && !t->phony) {
		fflush(stdout);
		if (parent)
			dprintf(2, "%s: *** No rule to make target '%s', needed by '%s'.%s\n", prog(), name, parent, opt_k ? "" : "  Stop.");
		else
			dprintf(2, "%s: *** No rule to make target '%s'.%s\n", prog(), name, opt_k ? "" : "  Stop.");
		restore_tvars(sv, nsv);
		t->state = 2;
		t->failed = 1;
		if (!opt_k)
			exit(2);
		return 1;
	}
	if (t->phony || t->mtime < 0 || opt_B)
		need = 1;
	if (need && t->nrecipe) {
		if (opt_q) {
			restore_tvars(sv, nsv);
			t->state = 2;
			t->failed = 1;
			stopped = 1;
			return 1;
		}
		set_auto(t);
		for (i = 0; i < t->nrecipe; i++) {
			int r = run_line(t, &t->recipe[i]);
			if (r) {
				failed = 1;
				break;
			}
		}
		t->remade = 1;
		t->mtime = file_mtime(name);
		if (opt_n && t->mtime >= 0)
			t->mtime = 0x7fffffffffffffffLL;
	} else if (need && t->mtime < 0) {
		t->remade = 1;
	}
	restore_tvars(sv, nsv);
	t->state = 2;
	t->failed = failed;
	return failed;
}

static char *dir_msg_cwd;

static void dir_message(int entering)
{
	if (opt_no_dir || !opt_w)
		return;
	printf("%s: %s directory '%s'\n", prog(), entering ? "Entering" : "Leaving", dir_msg_cwd);
	fflush(stdout);
}

static void on_signal(int sig)
{
	got_sig = sig;
}

static void usage(void)
{
	printf("Usage: make [options] [target] ...\n"
	       "Options:\n"
	       "  -B                          Unconditionally make all targets.\n"
	       "  -C DIRECTORY                Change to DIRECTORY before doing anything.\n"
	       "  -e                          Environment variables override makefiles.\n"
	       "  -f FILE                     Read FILE as a makefile.\n"
	       "  -i                          Ignore errors from recipes.\n"
	       "  -j [N]                      Accepted; recipes run one at a time.\n"
	       "  -k                          Keep going when some targets can't be made.\n"
	       "  -n                          Don't actually run any recipe; just print them.\n"
	       "  -q                          Run no recipe; exit status says if up to date.\n"
	       "  -r                          Disable the built-in implicit rules.\n"
	       "  -s                          Don't echo recipes.\n"
	       "  -w                          Print the current directory.\n"
	       "  --no-print-directory        Turn off -w.\n");
}

int main(int argc, char **argv)
{
	extern char **environ;
	char **files = NULL, **goals = NULL, *dir = NULL;
	int nfiles = 0, ngoals = 0, i, ret = 0;
	char cwd[4096], buf[64];
	struct str flags = { 0 }, cmdvars = { 0 };
	struct var *mv;
	const char *mf = getenv("MAKEFLAGS"), *ml = getenv("MAKELEVEL");
	char **args;
	const char *aop;
	int nargs = 0, aoplen;
	setvbuf(stdout, NULL, _IOLBF, 0);
	level = ml ? atoi(ml) : 0;
	args = xmalloc((argc + 64) * sizeof *args);
	if (mf && *mf) {
		int n, k, dd = 0;
		char **w = split_escaped(mf, &n);
		for (k = 0; k < n; k++) {
			if (!strcmp(w[k], "--")) {
				dd = 1;
				continue;
			}
			if (dd || strchr(w[k], '='))
				args[nargs++] = w[k];
			else if (w[k][0] == '-')
				args[nargs++] = w[k];
			else if (k == 0) {
				char *f = xmalloc(strlen(w[k]) + 2);
				sprintf(f, "-%s", w[k]);
				args[nargs++] = f;
			}
		}
	}
	for (i = 1; i < argc; i++)
		args[nargs++] = argv[i];
	args[nargs] = NULL;
	for (i = 0; i < nargs; i++) {
		char *a = args[i];
		if (!strcmp(a, "--")) {
			for (i++; i < nargs; i++) {
				a = args[i];
				if (strchr(a, '=') && find_assign(a, &aop, &aoplen)) {
					const char *q;
					if (cmdvars.len)
						sputc(&cmdvars, ' ');
					for (q = a; *q; q++) {
						if (*q == ' ' || *q == '\\')
							sputc(&cmdvars, '\\');
						sputc(&cmdvars, *q);
					}
				} else {
					goals = xrealloc(goals, (ngoals + 1) * sizeof *goals);
					goals[ngoals++] = a;
				}
			}
			break;
		}
		if (a[0] == '-' && a[1] == '-') {
			if (!strcmp(a, "--no-print-directory"))
				opt_no_dir = 1;
			else if (!strcmp(a, "--print-directory"))
				opt_w = 1;
			else if (!strcmp(a, "--help")) {
				usage();
				return 0;
			} else if (!strcmp(a, "--version")) {
				printf("Bishop make 1.0\n");
				return 0;
			} else if (!strncmp(a, "--directory=", 12))
				dir = a + 12;
			else if (!strncmp(a, "--file=", 7) || !strncmp(a, "--makefile=", 11)) {
				files = xrealloc(files, (nfiles + 1) * sizeof *files);
				files[nfiles++] = strchr(a, '=') + 1;
			} else if (!strcmp(a, "--just-print") || !strcmp(a, "--dry-run"))
				opt_n = 1;
			else if (!strcmp(a, "--silent") || !strcmp(a, "--quiet"))
				opt_s = 1;
			else if (!strcmp(a, "--keep-going"))
				opt_k = 1;
			else if (!strcmp(a, "--always-make"))
				opt_B = 1;
			else if (!strcmp(a, "--question"))
				opt_q = 1;
			else if (!strcmp(a, "--ignore-errors"))
				opt_i = 1;
			else if (!strcmp(a, "--no-builtin-rules"))
				opt_r = 1;
			else if (!strcmp(a, "--no-builtin-variables"))
				opt_r = opt_R = 1;
			else if (!strcmp(a, "--environment-overrides"))
				opt_e = 1;
			else if (!strncmp(a, "--jobs", 6))
				;
			else if (a[2]) {
				dprintf(2, "make: unrecognized option '%s'\n", a);
				usage();
				return 2;
			}
			continue;
		}
		if (a[0] == '-' && a[1]) {
			int k;
			for (k = 1; a[k]; k++) {
				char c = a[k];
				const char *val = NULL;
				if (c == 'f' || c == 'C' || c == 'I' || c == 'o' || c == 'W') {
					if (a[k + 1])
						val = a + k + 1;
					else if (i + 1 < nargs)
						val = args[++i];
					else {
						dprintf(2, "make: option requires an argument -- '%c'\n", c);
						return 2;
					}
					if (c == 'f') {
						files = xrealloc(files, (nfiles + 1) * sizeof *files);
						files[nfiles++] = (char *)val;
					} else if (c == 'C') {
						dir = (char *)val;
					}
					break;
				}
				if (c == 'j' || c == 'l') {
					while (a[k + 1] >= '0' && a[k + 1] <= '9')
						k++;
					if (!a[k + 1] && i + 1 < nargs && args[i + 1][0] >= '0' && args[i + 1][0] <= '9')
						i++;
					continue;
				}
				switch (c) {
				case 'n': opt_n = 1; break;
				case 's': opt_s = 1; break;
				case 'k': opt_k = 1; break;
				case 'S': opt_k = 0; break;
				case 'i': opt_i = 1; break;
				case 'B': opt_B = 1; break;
				case 'q': opt_q = 1; break;
				case 'e': opt_e = 1; break;
				case 'r': opt_r = 1; break;
				case 'R': opt_r = opt_R = 1; break;
				case 'w': opt_w = 1; break;
				case 'h': usage(); return 0;
				case 'v': printf("Bishop make 1.0\n"); return 0;
				case 'd': case 'p': case 't': break;
				default:
					dprintf(2, "make: invalid option -- '%c'\n", c);
					usage();
					return 2;
				}
			}
			continue;
		}
		if (strchr(a, '=') && find_assign(a, &aop, &aoplen)) {
			if (cmdvars.len)
				sputc(&cmdvars, ' ');
			{
				const char *q;
				for (q = a; *q; q++) {
					if (*q == ' ' || *q == '\\')
						sputc(&cmdvars, '\\');
					sputc(&cmdvars, *q);
				}
			}
			continue;
		}
		goals = xrealloc(goals, (ngoals + 1) * sizeof *goals);
		goals[ngoals++] = a;
	}
	if (dir) {
		if (chdir(dir) < 0) {
			dprintf(2, "make: *** %s: %s.  Stop.\n", dir, strerror(errno));
			return 2;
		}
		opt_w = 1;
	}
	if (level > 0)
		opt_w = 1;
	if (opt_s)
		opt_no_dir = 1;
	if (!getcwd(cwd, sizeof cwd))
		strcpy(cwd, ".");
	dir_msg_cwd = cwd;
	for (i = 0; i < 3; i++) {
		sig_ignored[i] = signal(sigs[i], on_signal) == SIG_IGN;
		if (sig_ignored[i])
			signal(sigs[i], SIG_IGN);
	}
	for (i = 0; environ[i]; i++) {
		char *eq = strchr(environ[i], '=');
		char *nm;
		if (!eq)
			continue;
		nm = xstrndup(environ[i], eq - environ[i]);
		if (strcmp(nm, "MAKEFLAGS") && strcmp(nm, "SHELL") && strcmp(nm, "MAKELEVEL") && strcmp(nm, "MFLAGS"))
			var_set(nm, eq + 1, 1, opt_e ? O_ENV_OVERRIDE : O_ENV);
		free(nm);
	}
	builtin_defaults();
	var_set("SHELL", "/bin/sh", 1, O_DEFAULT);
	var_set(".SHELLFLAGS", "-c", 1, O_DEFAULT);
	var_set("CURDIR", cwd, 0, O_FILE);
	if (argv[0][0] == '/' || !strchr(argv[0], '/'))
		make_path = xstrdup(argv[0]);
	else
		make_path = abspath(argv[0]);
	var_set("MAKE", make_path, 1, O_DEFAULT);
	var_set("MAKE_COMMAND", make_path, 1, O_DEFAULT);
	snprintf(buf, sizeof buf, "%d", level);
	var_set("MAKELEVEL", buf, 0, O_ENV);
	var_set("MAKEFILE_LIST", "", 0, O_FILE);
	{
		struct str g = { 0 };
		for (i = 0; i < ngoals; i++) {
			if (i)
				sputc(&g, ' ');
			sputs(&g, goals[i]);
		}
		var_set("MAKECMDGOALS", g.s ? g.s : "", 0, O_DEFAULT);
		free(g.s);
	}
	if (cmdvars.s) {
		struct str cur = { 0 };
		const char *q = cmdvars.s;
		for (;;) {
			if (*q == '\\' && q[1]) {
				sputc(&cur, q[1]);
				q += 2;
				continue;
			}
			if (*q == ' ' || !*q) {
				if (cur.s) {
					const char *op;
					int oplen;
					const char *eq = find_assign(cur.s, &op, &oplen);
					if (eq) {
						char *nm = xstrndup(cur.s, op - cur.s);
						char opb[4];
						memcpy(opb, op, oplen);
						opb[oplen] = 0;
						assign(trim(nm), opb, eq + 1, O_CMDLINE);
						free(nm);
					}
					free(cur.s);
					cur.s = NULL;
					cur.len = cur.cap = 0;
				}
				if (!*q)
					break;
				q++;
				continue;
			}
			sputc(&cur, *q++);
		}
	}
	if (opt_n)
		sputc(&flags, 'n');
	if (opt_s)
		sputc(&flags, 's');
	if (opt_k)
		sputc(&flags, 'k');
	if (opt_i)
		sputc(&flags, 'i');
	if (opt_B)
		sputc(&flags, 'B');
	if (opt_e)
		sputc(&flags, 'e');
	if (opt_r)
		sputc(&flags, 'r');
	if (opt_R)
		sputc(&flags, 'R');
	if (cmdvars.s) {
		if (flags.len)
			sputc(&flags, ' ');
		sputs(&flags, "-- ");
		sputs(&flags, cmdvars.s);
	}
	mv = var_set("MAKEFLAGS", flags.s ? flags.s : "", 0, O_FILE);
	mv->export = 1;
	var_get("MAKELEVEL")->export = 1;
	dir_message(1);
	if (!nfiles) {
		static char *defs[] = { "GNUmakefile", "makefile", "Makefile" };
		for (i = 0; i < 3; i++)
			if (access(defs[i], F_OK) == 0) {
				files = xmalloc(sizeof *files);
				files[nfiles++] = defs[i];
				break;
			}
	}
	for (i = 0; i < nfiles; i++) {
		char *text;
		if (read_file(files[i], &text) < 0) {
			fflush(stdout);
			dprintf(2, "make: %s: %s\n", files[i], strerror(errno));
			dprintf(2, "make: *** No rule to make target '%s'.  Stop.\n", files[i]);
			return 2;
		}
		add_list("MAKEFILE_LIST", files[i]);
		parse_text(text, files[i]);
		free(text);
	}
	{
		struct var *dg = var_get(".DEFAULT_GOAL");
		if (dg && *dg->value) {
			free(default_goal);
			default_goal = strip_ws(dg->value);
		}
	}
	if (!ngoals) {
		if (!default_goal) {
			fflush(stdout);
			if (!nfiles)
				dprintf(2, "make: *** No targets specified and no makefile found.  Stop.\n");
			else
				dprintf(2, "make: *** No targets.  Stop.\n");
			dir_message(0);
			return 2;
		}
		goals = xmalloc(sizeof *goals);
		goals[ngoals++] = default_goal;
	}
	for (i = 0; i < ngoals; i++) {
		int before = commands_started, r;
		struct target *t;
		r = build(goals[i], NULL, 0);
		t = tgt_get(goals[i], 0);
		if (r) {
			ret = opt_q && stopped ? 1 : 2;
			if (!opt_k)
				break;
			continue;
		}
		if (opt_q)
			continue;
		if (commands_started == before && t) {
			if (t->phony || !t->nrecipe)
				printf("%s: Nothing to be done for '%s'.\n", prog(), goals[i]);
			else
				printf("%s: '%s' is up to date.\n", prog(), goals[i]);
		}
	}
	fflush(stdout);
	dir_message(0);
	return ret;
}
