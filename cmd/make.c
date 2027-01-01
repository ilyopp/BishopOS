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
	const char *b = s;
	int depth = 0, most = 2;
	char **v;
	for (; *s; s++)
		most += *s == ',';
	v = xmalloc(most * sizeof *v);
	s = b;
	*n = 0;
	for (; *s; s++) {
		if (*s == '(' || *s == '{')
			depth++;
		else if (*s == ')' || *s == '}')
			depth--;
		else if (*s == ',' && !depth && (!max || *n < max - 1)) {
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

static void add_word(struct str *o, const char *word)
{
	if (o->len)
		sputc(o, ' ');
	sputs(o, word);
}

static void fn_subst(struct str *o, char **a, int n)
{
	const char *p = a[2], *q;
	size_t from = strlen(a[0]);
	(void)n;
	while (from && (q = strstr(p, a[0]))) {
		sput(o, p, q - p);
		sputs(o, a[1]);
		p = q + from;
	}
	sputs(o, p);
	if (!from)
		sputs(o, a[1]);
}

static void fn_patsubst(struct str *o, char **a, int n)
{
	char *from = strip_ws(a[0]), *to = strip_ws(a[1]), *r = patsubst(from, to, a[2]);
	(void)n;
	sputs(o, r);
	free(from);
	free(to);
	free(r);
}

static void fn_strip(struct str *o, char **a, int n)
{
	char *s = strip_ws(a[0]);
	(void)n;
	sputs(o, s);
	free(s);
}

static void fn_findstring(struct str *o, char **a, int n)
{
	(void)n;
	if (strstr(a[1], a[0]))
		sputs(o, a[0]);
}

static void filter(struct str *o, char **a, int keep)
{
	int np, nw, i, k;
	char **p = split(a[0], &np), **w = split(a[1], &nw);
	for (i = 0; i < nw; i++) {
		int match = 0;
		for (k = 0; k < np && !match; k++)
			match = pat_match(p[k], w[i], NULL, NULL);
		if (match == keep)
			add_word(o, w[i]);
	}
	free_words(p, np);
	free_words(w, nw);
}

static void fn_filter(struct str *o, char **a, int n)
{
	(void)n;
	filter(o, a, 1);
}

static void fn_filter_out(struct str *o, char **a, int n)
{
	(void)n;
	filter(o, a, 0);
}

static void fn_sort(struct str *o, char **a, int n)
{
	int i;
	char **w = split(a[0], &n);
	qsort(w, n, sizeof *w, cmp_str);
	for (i = 0; i < n; i++)
		if (!i || strcmp(w[i], w[i - 1]))
			add_word(o, w[i]);
	free_words(w, n);
}

static void put_number(struct str *o, int v)
{
	char buf[16];
	snprintf(buf, sizeof buf, "%d", v);
	sputs(o, buf);
}

static void fn_words(struct str *o, char **a, int n)
{
	char **w = split(a[0], &n);
	put_number(o, n);
	free_words(w, n);
}

static void word_range(struct str *o, const char *text, long first, long last)
{
	int n;
	long i;
	char **w = split(text, &n);
	for (i = first < 1 ? 1 : first; i <= last && i <= n; i++)
		add_word(o, w[i - 1]);
	free_words(w, n);
}

static void fn_word(struct str *o, char **a, int n)
{
	long k = strtol(a[0], NULL, 10);
	(void)n;
	if (k <= 0)
		fatal("first argument to 'word' function must be greater than 0");
	word_range(o, a[1], k, k);
}

static void fn_wordlist(struct str *o, char **a, int n)
{
	(void)n;
	word_range(o, a[2], strtol(a[0], NULL, 10), strtol(a[1], NULL, 10));
}

static void fn_firstword(struct str *o, char **a, int n)
{
	(void)n;
	word_range(o, a[0], 1, 1);
}

static void fn_lastword(struct str *o, char **a, int n)
{
	char **w = split(a[0], &n);
	if (n)
		sputs(o, w[n - 1]);
	free_words(w, n);
}

static const char *name_dot(const char *path)
{
	const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
	return dot && (!slash || dot > slash) ? dot : NULL;
}

static void fn_dir(struct str *o, char **a, int n)
{
	int i;
	char **w = split(a[0], &n);
	for (i = 0; i < n; i++) {
		char *slash = strrchr(w[i], '/');
		if (slash)
			slash[1] = 0;
		add_word(o, slash ? w[i] : "./");
	}
	free_words(w, n);
}

static void fn_notdir(struct str *o, char **a, int n)
{
	int i;
	char **w = split(a[0], &n);
	for (i = 0; i < n; i++) {
		char *slash = strrchr(w[i], '/');
		add_word(o, slash ? slash + 1 : w[i]);
	}
	free_words(w, n);
}

static void fn_suffix(struct str *o, char **a, int n)
{
	int i;
	char **w = split(a[0], &n);
	for (i = 0; i < n; i++)
		if (name_dot(w[i]))
			add_word(o, name_dot(w[i]));
	free_words(w, n);
}

static void fn_basename(struct str *o, char **a, int n)
{
	int i;
	char **w = split(a[0], &n);
	for (i = 0; i < n; i++) {
		const char *dot = name_dot(w[i]);
		if (dot)
			w[i][dot - w[i]] = 0;
		add_word(o, w[i]);
	}
	free_words(w, n);
}

static void wrap_words(struct str *o, const char *before, const char *text, const char *after)
{
	int n, i;
	char **w = split(text, &n);
	for (i = 0; i < n; i++) {
		add_word(o, before);
		sputs(o, w[i]);
		sputs(o, after);
	}
	free_words(w, n);
}

static void fn_addsuffix(struct str *o, char **a, int n)
{
	(void)n;
	wrap_words(o, "", a[1], a[0]);
}

static void fn_addprefix(struct str *o, char **a, int n)
{
	(void)n;
	wrap_words(o, a[0], a[1], "");
}

static void fn_join(struct str *o, char **a, int n)
{
	int na, nb, i;
	char **first = split(a[0], &na), **second = split(a[1], &nb);
	(void)n;
	for (i = 0; i < na || i < nb; i++) {
		add_word(o, i < na ? first[i] : "");
		sputs(o, i < nb ? second[i] : "");
	}
	free_words(first, na);
	free_words(second, nb);
}

static void fn_wildcard(struct str *o, char **a, int n)
{
	int i;
	size_t k;
	char **w = split(a[0], &n);
	for (i = 0; i < n; i++) {
		glob_t g;
		if (glob(w[i], 0, NULL, &g))
			continue;
		for (k = 0; k < g.gl_pathc; k++)
			add_word(o, g.gl_pathv[k]);
		globfree(&g);
	}
	free_words(w, n);
}

static void full_paths(struct str *o, const char *text, int real)
{
	int n, i;
	char **w = split(text, &n);
	for (i = 0; i < n; i++) {
		char *path = real ? realpath(w[i], NULL) : abspath(w[i]);
		if (path)
			add_word(o, path);
		free(path);
	}
	free_words(w, n);
}

static void fn_realpath(struct str *o, char **a, int n)
{
	(void)n;
	full_paths(o, a[0], 1);
}

static void fn_abspath(struct str *o, char **a, int n)
{
	(void)n;
	full_paths(o, a[0], 0);
}

static void put_expanded(struct str *o, const char *text)
{
	char *s = expand(text);
	sputs(o, s);
	free(s);
}

static char *expand_strip(const char *text)
{
	char *s = expand(text), *r = strip_ws(s);
	free(s);
	return r;
}

static void fn_if(struct str *o, char **a, int n)
{
	char *cond = expand_strip(a[0]);
	if (*cond)
		put_expanded(o, a[1]);
	else if (n > 2)
		put_expanded(o, a[2]);
	free(cond);
}

static void fn_or(struct str *o, char **a, int n)
{
	int i;
	for (i = 0; i < n && !o->len; i++) {
		char *s = expand_strip(a[i]);
		sputs(o, s);
		free(s);
	}
}

static void fn_and(struct str *o, char **a, int n)
{
	char *s = NULL;
	int i;
	for (i = 0; i < n && (!s || *s); i++) {
		free(s);
		s = expand_strip(a[i]);
	}
	sputs(o, s);
	free(s);
}

static struct var *hide_var(const char *name)
{
	struct var **at = &vars[hash(name)], *v;
	while (*at && strcmp((*at)->name, name))
		at = &(*at)->next;
	if ((v = *at))
		*at = v->next;
	return v;
}

static void unhide_var(const char *name, struct var *v)
{
	unsigned h = hash(name);
	var_del(name);
	if (v) {
		v->next = vars[h];
		vars[h] = v;
	}
}

static void fn_foreach(struct str *o, char **a, int n)
{
	char *name = expand_strip(a[0]), *list = expand(a[1]), **w = split(list, &n);
	struct var *old = hide_var(name);
	int i;
	for (i = 0; i < n; i++) {
		var_set(name, w[i], 0, O_AUTO);
		if (i)
			sputc(o, ' ');
		put_expanded(o, a[2]);
	}
	unhide_var(name, old);
	free_words(w, n);
	free(list);
	free(name);
}

static void fn_call(struct str *o, char **a, int n)
{
	char num[16], *name = expand_strip(a[0]);
	struct var **old = xmalloc(n * sizeof *old), *v;
	int i;
	for (i = 1; i < n; i++) {
		char *value = expand(a[i]);
		free(a[i]);
		a[i] = value;
	}
	for (i = 1; i < n; i++) {
		snprintf(num, sizeof num, "%d", i);
		old[i] = hide_var(num);
		var_set(num, a[i], 0, O_AUTO);
	}
	if ((v = var_get(name))) {
		if (v->recursive)
			put_expanded(o, v->value);
		else
			sputs(o, v->value);
	}
	for (i = 1; i < n; i++) {
		snprintf(num, sizeof num, "%d", i);
		unhide_var(num, old[i]);
	}
	free(old);
	free(name);
}

static struct var *named_var(const char *text)
{
	char *name = strip_ws(text);
	struct var *v = var_get(name);
	free(name);
	return v;
}

static void fn_value(struct str *o, char **a, int n)
{
	struct var *v = named_var(a[0]);
	(void)n;
	if (v)
		sputs(o, v->value);
}

static void fn_origin(struct str *o, char **a, int n)
{
	static const char *const names[] = { "default", "environment", "file", "environment override", "command line",
		"override", "automatic" };
	struct var *v = named_var(a[0]);
	(void)n;
	sputs(o, v ? names[v->origin] : "undefined");
}

static void fn_flavor(struct str *o, char **a, int n)
{
	struct var *v = named_var(a[0]);
	(void)n;
	sputs(o, !v ? "undefined" : v->recursive ? "recursive" : "simple");
}

static void fn_eval(struct str *o, char **a, int n)
{
	(void)o;
	(void)n;
	parse_text(a[0], cur_file);
}

static void fn_shell(struct str *o, char **a, int n)
{
	char buf[16], *out = run_shell(a[0], &n);
	snprintf(buf, sizeof buf, "%d", n);
	var_set(".SHELLSTATUS", buf, 0, O_AUTO);
	sputs(o, out);
	free(out);
}

static void fn_info(struct str *o, char **a, int n)
{
	(void)o;
	(void)n;
	printf("%s\n", a[0]);
}

static void fn_warning(struct str *o, char **a, int n)
{
	(void)o;
	(void)n;
	fflush(stdout);
	dprintf(2, "%s:%d: %s\n", cur_file, cur_line, a[0]);
}

static void fn_error(struct str *o, char **a, int n)
{
	(void)o;
	(void)n;
	fflush(stdout);
	fatal(a[0]);
}

enum { EXPANDED, RAW };

static const struct func {
	const char *name;
	void (*run)(struct str *o, char **a, int n);
	int min, max, raw;
} funcs[] = {
	{ "subst", fn_subst, 3, 3, EXPANDED },
	{ "patsubst", fn_patsubst, 3, 3, EXPANDED },
	{ "strip", fn_strip, 1, 1, EXPANDED },
	{ "findstring", fn_findstring, 2, 2, EXPANDED },
	{ "filter", fn_filter, 2, 2, EXPANDED },
	{ "filter-out", fn_filter_out, 2, 2, EXPANDED },
	{ "sort", fn_sort, 1, 1, EXPANDED },
	{ "word", fn_word, 2, 2, EXPANDED },
	{ "words", fn_words, 1, 1, EXPANDED },
	{ "wordlist", fn_wordlist, 3, 3, EXPANDED },
	{ "firstword", fn_firstword, 1, 1, EXPANDED },
	{ "lastword", fn_lastword, 1, 1, EXPANDED },
	{ "dir", fn_dir, 1, 1, EXPANDED },
	{ "notdir", fn_notdir, 1, 1, EXPANDED },
	{ "suffix", fn_suffix, 1, 1, EXPANDED },
	{ "basename", fn_basename, 1, 1, EXPANDED },
	{ "addsuffix", fn_addsuffix, 2, 2, EXPANDED },
	{ "addprefix", fn_addprefix, 2, 2, EXPANDED },
	{ "join", fn_join, 2, 2, EXPANDED },
	{ "wildcard", fn_wildcard, 1, 1, EXPANDED },
	{ "realpath", fn_realpath, 1, 1, EXPANDED },
	{ "abspath", fn_abspath, 1, 1, EXPANDED },
	{ "value", fn_value, 1, 1, EXPANDED },
	{ "origin", fn_origin, 1, 1, EXPANDED },
	{ "flavor", fn_flavor, 1, 1, EXPANDED },
	{ "eval", fn_eval, 1, 1, EXPANDED },
	{ "shell", fn_shell, 1, 1, EXPANDED },
	{ "info", fn_info, 1, 1, EXPANDED },
	{ "warning", fn_warning, 1, 1, EXPANDED },
	{ "error", fn_error, 1, 1, EXPANDED },
	{ "if", fn_if, 2, 3, RAW },
	{ "or", fn_or, 1, 0, RAW },
	{ "and", fn_and, 1, 0, RAW },
	{ "foreach", fn_foreach, 3, 3, RAW },
	{ "call", fn_call, 1, 0, RAW },
};

static const struct func *find_func(const char *ref)
{
	size_t i, l = strcspn(ref, " \t\n");
	for (i = 0; ref[l] && i < sizeof funcs / sizeof *funcs; i++)
		if (strlen(funcs[i].name) == l && !strncmp(ref, funcs[i].name, l))
			return &funcs[i];
	return NULL;
}

static void call_func(struct str *o, const struct func *f, const char *args)
{
	struct str own = { 0 };
	char msg[128], **a;
	int n, i;
	while (is_space(*args))
		args++;
	a = split_args(args, f->max, &n);
	if (n < f->min) {
		snprintf(msg, sizeof msg, "insufficient number of arguments (%d) to function '%s'", n, f->name);
		fatal(msg);
	}
	for (i = 0; i < n && !f->raw; i++) {
		char *value = expand(a[i]);
		free(a[i]);
		a[i] = value;
	}
	f->run(&own, a, n);
	if (own.s)
		sputs(o, own.s);
	free(own.s);
	free_words(a, n);
}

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
	const struct func *f;
	int depth = 0;
	char *name, *val;
	if ((f = find_func(ref))) {
		call_func(o, f, ref + strlen(f->name));
		return;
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

static const struct flag {
	char letter;
	int *value;
	const char *name;
} flags[] = {
	{ 'n', &opt_n, "dry-run" },
	{ 'n', &opt_n, "just-print" },
	{ 's', &opt_s, "silent" },
	{ 's', &opt_s, "quiet" },
	{ 'k', &opt_k, "keep-going" },
	{ 'i', &opt_i, "ignore-errors" },
	{ 'B', &opt_B, "always-make" },
	{ 'e', &opt_e, "environment-overrides" },
	{ 'r', &opt_r, "no-builtin-rules" },
	{ 'R', &opt_R, "no-builtin-variables" },
	{ 'q', &opt_q, "question" },
	{ 'w', &opt_w, "print-directory" },
	{ 0, &opt_no_dir, "no-print-directory" },
};
#define NFLAGS (sizeof flags / sizeof *flags)

struct list {
	char **v;
	int n;
};

static struct list makefiles, goals;
static struct str cmdvars;
static const char *start_dir;

static void list_add(struct list *l, const char *s)
{
	l->v = xrealloc(l->v, (l->n + 1) * sizeof *l->v);
	l->v[l->n++] = (char *)s;
}

static void bad_usage(const char *fmt, const char *what)
{
	dprintf(2, fmt, what);
	usage();
	exit(2);
}

static void print_version(void)
{
	printf("Bishop make 1.0\n");
	exit(0);
}

static void goal_or_variable(const char *arg)
{
	const char *op;
	int oplen;
	if (!strchr(arg, '=') || !find_assign(arg, &op, &oplen)) {
		list_add(&goals, arg);
		return;
	}
	if (cmdvars.len)
		sputc(&cmdvars, ' ');
	for (; *arg; arg++) {
		if (*arg == ' ' || *arg == '\\')
			sputc(&cmdvars, '\\');
		sputc(&cmdvars, *arg);
	}
}

static void long_option(const char *arg)
{
	const char *name = arg + 2;
	size_t i;
	for (i = 0; i < NFLAGS; i++)
		if (!strcmp(name, flags[i].name)) {
			*flags[i].value = 1;
			return;
		}
	if (!strcmp(name, "help")) {
		usage();
		exit(0);
	}
	if (!strcmp(name, "version"))
		print_version();
	if (!strncmp(name, "directory=", 10))
		start_dir = name + 10;
	else if (!strncmp(name, "file=", 5) || !strncmp(name, "makefile=", 9))
		list_add(&makefiles, strchr(name, '=') + 1);
	else if (strncmp(name, "jobs", 4))
		bad_usage("make: unrecognized option '%s'\n", arg);
}

static int short_options(char **args, int i)
{
	const char *p;
	size_t k;
	for (p = args[i] + 1; *p; p++) {
		char letter[2] = { *p, 0 };
		if (strchr("fCIoW", *p)) {
			const char *value = p[1] ? p + 1 : args[++i];
			if (!value) {
				dprintf(2, "make: option requires an argument -- '%c'\n", *p);
				exit(2);
			}
			if (*p == 'f')
				list_add(&makefiles, value);
			else if (*p == 'C')
				start_dir = value;
			return i;
		}
		if (*p == 'j' || *p == 'l') {
			p += strspn(p + 1, "0123456789");
			if (!p[1] && args[i + 1] && args[i + 1][0] >= '0' && args[i + 1][0] <= '9')
				i++;
			continue;
		}
		for (k = 0; k < NFLAGS && flags[k].letter != *p; k++)
			;
		if (k < NFLAGS) {
			*flags[k].value = 1;
		} else if (*p == 'S') {
			opt_k = 0;
		} else if (*p == 'h') {
			usage();
			exit(0);
		} else if (*p == 'v') {
			print_version();
		} else if (!strchr("dpt", *p)) {
			bad_usage("make: invalid option -- '%s'\n", letter);
		}
	}
	return i;
}

static void read_options(char **args)
{
	int i;
	for (i = 0; args[i]; i++) {
		if (!strcmp(args[i], "--")) {
			while (args[++i])
				goal_or_variable(args[i]);
			break;
		}
		if (args[i][0] != '-' || !args[i][1])
			goal_or_variable(args[i]);
		else if (args[i][1] == '-')
			long_option(args[i]);
		else
			i = short_options(args, i);
	}
	opt_r |= opt_R;
}

static char **all_args(char **argv)
{
	const char *inherited = getenv("MAKEFLAGS");
	struct list args = { 0 };
	int n, i, past_flags = 0;
	if (inherited && *inherited) {
		char **w = split_escaped(inherited, &n);
		for (i = 0; i < n; i++) {
			if (!strcmp(w[i], "--")) {
				past_flags = 1;
			} else if (past_flags || w[i][0] == '-' || strchr(w[i], '=')) {
				list_add(&args, w[i]);
			} else if (!i) {
				char *letters = xmalloc(strlen(w[i]) + 2);
				sprintf(letters, "-%s", w[i]);
				list_add(&args, letters);
			}
		}
	}
	while (*++argv)
		list_add(&args, *argv);
	list_add(&args, NULL);
	return args.v;
}

static void import_environment(void)
{
	static const char *const ours[] = { "MAKEFLAGS", "MAKELEVEL", "MFLAGS", "SHELL" };
	extern char **environ;
	size_t k;
	int i;
	for (i = 0; environ[i]; i++) {
		char *eq = strchr(environ[i], '='), *name;
		if (!eq)
			continue;
		name = xstrndup(environ[i], eq - environ[i]);
		for (k = 0; k < 4 && strcmp(name, ours[k]); k++)
			;
		if (k == 4)
			var_set(name, eq + 1, 1, opt_e ? O_ENV_OVERRIDE : O_ENV);
		free(name);
	}
}

static void set_variables(const char *self, const char *cwd)
{
	char num[16];
	int i;
	builtin_defaults();
	make_path = self[0] == '/' || !strchr(self, '/') ? xstrdup(self) : abspath(self);
	snprintf(num, sizeof num, "%d", level);
	var_set("SHELL", "/bin/sh", 1, O_DEFAULT);
	var_set(".SHELLFLAGS", "-c", 1, O_DEFAULT);
	var_set("CURDIR", cwd, 0, O_FILE);
	var_set("MAKE", make_path, 1, O_DEFAULT);
	var_set("MAKE_COMMAND", make_path, 1, O_DEFAULT);
	var_set("MAKELEVEL", num, 0, O_ENV)->export = 1;
	var_set("MAKEFILE_LIST", "", 0, O_FILE);
	var_set("MAKECMDGOALS", "", 0, O_DEFAULT);
	for (i = 0; i < goals.n; i++)
		add_list("MAKECMDGOALS", goals.v[i]);
}

static void set_command_line_variables(void)
{
	int n, i, oplen;
	char **w = split_escaped(cmdvars.s ? cmdvars.s : "", &n);
	for (i = 0; i < n; i++) {
		char kind[4], *name;
		const char *op, *eq = find_assign(w[i], &op, &oplen);
		if (!eq)
			continue;
		name = xstrndup(w[i], op - w[i]);
		snprintf(kind, sizeof kind, "%.*s", oplen, op);
		assign(trim(name), kind, eq + 1, O_CMDLINE);
		free(name);
	}
	free_words(w, n);
}

static void export_flags(void)
{
	struct str s = { 0 };
	size_t i;
	for (i = 0; i < NFLAGS; i++)
		if (*flags[i].value && flags[i].letter && !strchr("qw", flags[i].letter) &&
		    (!i || flags[i].letter != flags[i - 1].letter))
			sputc(&s, flags[i].letter);
	if (cmdvars.s) {
		sputs(&s, s.len ? " -- " : "-- ");
		sputs(&s, cmdvars.s);
	}
	var_set("MAKEFLAGS", s.s ? s.s : "", 0, O_FILE)->export = 1;
	free(s.s);
}

static int read_makefiles(void)
{
	static const char *const usual[] = { "GNUmakefile", "makefile", "Makefile" };
	struct var *goal;
	char *text;
	int i;
	for (i = 0; i < 3 && !makefiles.n; i++)
		if (access(usual[i], F_OK) == 0)
			list_add(&makefiles, usual[i]);
	for (i = 0; i < makefiles.n; i++) {
		if (read_file(makefiles.v[i], &text) < 0) {
			fflush(stdout);
			dprintf(2, "make: %s: %s\n", makefiles.v[i], strerror(errno));
			dprintf(2, "make: *** No rule to make target '%s'.  Stop.\n", makefiles.v[i]);
			return -1;
		}
		add_list("MAKEFILE_LIST", makefiles.v[i]);
		parse_text(text, makefiles.v[i]);
		free(text);
	}
	goal = var_get(".DEFAULT_GOAL");
	if (goal && *goal->value) {
		free(default_goal);
		default_goal = strip_ws(goal->value);
	}
	return 0;
}

static int build_goals(void)
{
	int i, ret = 0;
	if (!goals.n && !default_goal) {
		fflush(stdout);
		dprintf(2, "make: *** No targets%s.  Stop.\n", makefiles.n ? "" : " specified and no makefile found");
		return 2;
	}
	if (!goals.n)
		list_add(&goals, default_goal);
	for (i = 0; i < goals.n; i++) {
		int before = commands_started, failed = build(goals.v[i], NULL, 0);
		struct target *t = tgt_get(goals.v[i], 0);
		if (failed) {
			ret = opt_q && stopped ? 1 : 2;
			if (!opt_k)
				break;
		} else if (!opt_q && commands_started == before && t) {
			printf(t->phony || !t->nrecipe ? "%s: Nothing to be done for '%s'.\n" : "%s: '%s' is up to date.\n", prog(),
			       goals.v[i]);
		}
	}
	return ret;
}

int main(int argc, char **argv)
{
	const char *parent = getenv("MAKELEVEL");
	char cwd[4096];
	int i, ret;
	(void)argc;
	setvbuf(stdout, NULL, _IOLBF, 0);
	level = parent ? atoi(parent) : 0;
	read_options(all_args(argv));
	if (start_dir && chdir(start_dir) < 0) {
		dprintf(2, "make: *** %s: %s.  Stop.\n", start_dir, strerror(errno));
		return 2;
	}
	opt_w |= start_dir || level > 0;
	opt_no_dir |= opt_s;
	if (!getcwd(cwd, sizeof cwd))
		strcpy(cwd, ".");
	dir_msg_cwd = cwd;
	for (i = 0; i < 3; i++) {
		sig_ignored[i] = signal(sigs[i], on_signal) == SIG_IGN;
		if (sig_ignored[i])
			signal(sigs[i], SIG_IGN);
	}
	import_environment();
	set_variables(argv[0], cwd);
	set_command_line_variables();
	export_flags();
	dir_message(1);
	if (read_makefiles() < 0)
		return 2;
	ret = build_goals();
	fflush(stdout);
	dir_message(0);
	return ret;
}
