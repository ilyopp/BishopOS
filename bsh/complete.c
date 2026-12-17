#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

enum {
	A_ALIAS, A_ARRAY, A_BINDING, A_BUILTIN, A_COMMAND, A_DIR, A_DISABLED, A_ENABLED, A_EXPORT, A_FILE, A_FUNC,
	A_GROUP, A_HELP, A_HOST, A_JOB, A_KEYWORD, A_RUNNING, A_SERVICE, A_SETOPT, A_SHOPT, A_SIGNAL, A_STOPPED,
	A_USER, A_VARIABLE, A_COUNT
};

enum { O_DEFAULT = 1, O_DIRNAMES = 2, O_FILENAMES = 4, O_NOQUOTE = 8, O_NOSORT = 16, O_NOSPACE = 32, O_PLUSDIRS = 64 };

static const struct {
	const char *name;
	char letter;
} actions[A_COUNT] = {
	{ "alias", 'a' }, { "arrayvar", 0 }, { "binding", 0 }, { "builtin", 'b' }, { "command", 'c' },
	{ "directory", 'd' }, { "disabled", 0 }, { "enabled", 0 }, { "export", 'e' }, { "file", 'f' },
	{ "function", 0 }, { "group", 'g' }, { "helptopic", 0 }, { "hostname", 0 }, { "job", 'j' },
	{ "keyword", 'k' }, { "running", 0 }, { "service", 's' }, { "setopt", 0 }, { "shopt", 0 },
	{ "signal", 0 }, { "stopped", 0 }, { "user", 'u' }, { "variable", 'v' },
};

static const struct {
	const char *name;
	int bit;
} options[] = {
	{ "default", O_DEFAULT }, { "dirnames", O_DIRNAMES }, { "filenames", O_FILENAMES }, { "noquote", O_NOQUOTE },
	{ "nosort", O_NOSORT }, { "nospace", O_NOSPACE }, { "plusdirs", O_PLUSDIRS }, { NULL, 0 },
};

enum { T_GLOB, T_WORDS, T_PREFIX, T_SUFFIX, T_FILTER, T_COMMAND, T_FUNC, T_COUNT };

static const char text_letters[] = "GWPSXCF";

struct spec {
	char *name;
	unsigned acts;
	int opts;
	char *text[T_COUNT];
};

static const struct {
	const char *cmds;
	int act;
} usual[] = {
	{ " cd pushd rmdir ", A_DIR },
	{ " type which command exec doas nohup env watch xargs hash ", A_COMMAND },
	{ " unset export readonly declare local ", A_VARIABLE },
	{ " fg bg disown jobs wait ", A_JOB },
	{ " alias unalias ", A_ALIAS },
	{ " help builtin enable ", A_BUILTIN },
	{ " trap ", A_SIGNAL },
	{ " shopt ", A_SHOPT },
	{ " su passwd ", A_USER },
	{ " ping ssh ", A_HOST },
	{ " bind ", A_BINDING },
};

static struct spec *specs;
static int nspecs;
static struct spec *current;
int completion_fold;

static int fits(const char *s, const char *word, size_t n)
{
	return !(completion_fold ? strncasecmp(s, word, n) : strncmp(s, word, n));
}

static void offer(const char *s, const char *word, struct strv *out)
{
	if (fits(s, word, strlen(word)))
		strv_push(out, xstrdup(s));
}

static void first_fields(const char *path, char sep, int field, const char *word, struct strv *out)
{
	char *text, *p, *nl, *e;
	int i;
	if (read_file(path, &text) < 0)
		return;
	for (p = text; *p; p = nl) {
		nl = strchr(p, '\n');
		if (nl)
			*nl++ = 0;
		else
			nl = p + strlen(p);
		if (*p == '#' || !*p)
			continue;
		if (sep) {
			if ((e = strchr(p, sep)))
				*e = 0;
			offer(p, word, out);
			continue;
		}
		for (i = 0; *p && *p != '#'; i++) {
			e = p + strcspn(p, " \t#");
			if (*e && *e != '#')
				*e++ = 0;
			else
				*e = 0;
			if (*p && i >= field)
				offer(p, word, out);
			p = e + strspn(e, " \t");
		}
	}
	free(text);
}

void complete_files(const char *word, int mode, struct strv *out)
{
	const char *base = strrchr(word, '/');
	struct sbuf dir = { 0 }, full = { 0 };
	struct dirent *e;
	struct stat st;
	size_t n;
	char *real;
	DIR *d;
	base = base ? base + 1 : word;
	n = base - word;
	sb_put(&dir, word, n);
	if (*word == '~') {
		char *slash = strchr(dir.s, '/');
		if (slash) {
			*slash = 0;
			real = expand_str(dir.s);
			*slash = '/';
			sb_puts(&full, real);
			sb_puts(&full, slash);
			free(real);
		}
	} else {
		sb_puts(&full, n ? dir.s : "./");
	}
	d = full.len ? opendir(full.s) : NULL;
	n = full.len;
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (e->d_name[0] == '.' && *base != '.') ||
		    !fits(e->d_name, base, strlen(base)))
			continue;
		full.len = n;
		sb_puts(&full, e->d_name);
		if (mode && (stat(full.s, &st) < 0 || (!S_ISDIR(st.st_mode) && (mode == 1 || access(full.s, X_OK) < 0))))
			continue;
		full.len = n;
		dir.len = base - word;
		sb_puts(&dir, e->d_name);
		strv_push(out, xstrdup(dir.s));
	}
	if (d)
		closedir(d);
	free(dir.s);
	free(full.s);
}

static void commands(const char *word, struct strv *out)
{
	const char *p = var_get("PATH"), *end, *s;
	struct sbuf b = { 0 };
	struct dirent *e;
	size_t n;
	DIR *d;
	int i;
	if (strchr(word, '/')) {
		complete_files(word, 2, out);
		return;
	}
	for (i = 0; (s = alias_name(i)); i++)
		offer(s, word, out);
	for (i = 0; (s = reserved_name(i)); i++)
		offer(s, word, out);
	for (i = 0; (s = func_name(i)); i++)
		offer(s, word, out);
	for (i = 0; (s = builtin_name(i)); i++)
		if (builtin_get(s))
			offer(s, word, out);
	for (; p; p = end ? end + 1 : NULL) {
		end = strchr(p, ':');
		b.len = 0;
		sb_put(&b, p, end ? (size_t)(end - p) : strlen(p));
		if (!b.len)
			sb_putc(&b, '.');
		sb_putc(&b, '/');
		n = b.len;
		d = opendir(b.s);
		while (d && (e = readdir(d))) {
			struct stat st;
			if (!fits(e->d_name, word, strlen(word)) || (*e->d_name == '.' && *word != '.'))
				continue;
			b.len = n;
			sb_puts(&b, e->d_name);
			if (stat(b.s, &st) == 0 && S_ISREG(st.st_mode) && access(b.s, X_OK) == 0)
				strv_push(out, xstrdup(e->d_name));
		}
		if (d)
			closedir(d);
	}
	free(b.s);
}

static void variables(const char *word, int kind, struct strv *out)
{
	struct strv v = { 0 };
	int i, ex, ro, in;
	var_names("", &v);
	for (i = 0; i < v.n; i++) {
		if (kind == A_ARRAY && arr_kind(v.v[i]) <= 0)
			continue;
		if (kind == A_EXPORT && (var_flags(v.v[i], &ex, &ro, &in) < 0 || !ex))
			continue;
		offer(v.v[i], word, out);
	}
	strv_free(&v);
}

static void act(int a, const char *word, struct strv *out)
{
	const char *s;
	char name[32];
	int i;
	switch (a) {
	case A_ALIAS:
		for (i = 0; (s = alias_name(i)); i++)
			offer(s, word, out);
		break;
	case A_ARRAY:
	case A_EXPORT:
	case A_VARIABLE:
		variables(word, a, out);
		break;
	case A_BINDING:
		for (i = 0; (s = edit_function(i)); i++)
			offer(s, word, out);
		break;
	case A_BUILTIN:
	case A_HELP:
	case A_ENABLED:
	case A_DISABLED:
		for (i = 0; (s = builtin_name(i)); i++)
			if (a == A_BUILTIN || a == A_HELP || !builtin_get(s) == (a == A_DISABLED))
				offer(s, word, out);
		break;
	case A_COMMAND:
		commands(word, out);
		break;
	case A_DIR:
		complete_files(word, 1, out);
		break;
	case A_FILE:
		complete_files(word, 0, out);
		break;
	case A_FUNC:
		for (i = 0; (s = func_name(i)); i++)
			offer(s, word, out);
		break;
	case A_GROUP:
		first_fields("/etc/group", ':', 0, word, out);
		break;
	case A_USER:
		first_fields("/etc/passwd", ':', 0, word, out);
		break;
	case A_HOST:
		first_fields("/etc/hosts", 0, 1, word, out);
		break;
	case A_SERVICE:
		first_fields("/etc/services", '\t', 0, word, out);
		break;
	case A_JOB:
	case A_RUNNING:
	case A_STOPPED:
		jobs_names(a == A_RUNNING ? 'r' : a == A_STOPPED ? 's' : 0, word, out);
		break;
	case A_KEYWORD:
		for (i = 0; (s = reserved_name(i)); i++)
			offer(s, word, out);
		break;
	case A_SETOPT:
		for (i = 0; (s = option_name(i)); i++)
			offer(s, word, out);
		break;
	case A_SHOPT:
		for (i = 0; (s = shopt_name(i)); i++)
			offer(s, word, out);
		break;
	case A_SIGNAL:
		for (i = 1; i < 65; i++) {
			s = signal_name(i);
			if (!s)
				continue;
			snprintf(name, sizeof name, "SIG%s", s);
			if (strncmp(word, "SIG", strlen(word) < 3 ? strlen(word) : 3))
				offer(s, word, out);
			else
				offer(name, word, out);
		}
	}
}

static void lines_of(const char *s, struct strv *out)
{
	const char *e;
	for (; *s; s = *e ? e + 1 : e) {
		e = strchr(s, '\n');
		if (!e)
			e = s + strlen(s);
		if (e > s)
			strv_push(out, xstrndup(s, e - s));
	}
}

static void run_hook(struct spec *sp, const char *cmd, const char *word, const char *prev, struct strv *out, int *again)
{
	char **vals, **keys;
	int i, n, st = status;
	if (sp->text[T_FUNC]) {
		struct node *fn = func_get(sp->text[T_FUNC]);
		char *argv[] = { sp->text[T_FUNC], (char *)cmd, (char *)word, (char *)prev, NULL };
		if (!fn) {
			sherr("%s: function not found\n", sp->text[T_FUNC]);
		} else {
			var_unset("COMPREPLY");
			i = call_function(fn, 4, argv, 0);
			if (again)
				*again = i == 124;
			n = arr_list("COMPREPLY", &vals, &keys);
			for (i = 0; i < n; i++)
				strv_push(out, vals[i]), free(keys[i]);
			free(vals);
			free(keys);
			var_unset("COMPREPLY");
		}
	}
	if (sp->text[T_COMMAND]) {
		struct sbuf b = { 0 }, o = { 0 };
		const char *args[3] = { cmd, word, prev };
		sb_puts(&b, sp->text[T_COMMAND]);
		for (i = 0; i < 3; i++) {
			char *q = single_quote(args[i]);
			sb_putc(&b, ' ');
			sb_puts(&b, q);
			free(q);
		}
		run_cmdsub(b.s, &o);
		if (o.s)
			lines_of(o.s, out);
		free(b.s);
		free(o.s);
	}
	status = st;
}

static void generate(struct spec *sp, const char *cmd, const char *word, const char *prev, struct strv *out, int *again)
{
	struct strv tmp = { 0 };
	int i, k;
	for (i = 0; i < A_COUNT; i++)
		if (sp->acts >> i & 1)
			act(i, word, out);
	if (sp->text[T_GLOB]) {
		int keep = opt_noglob;
		opt_noglob = 0;
		expand_fields(sp->text[T_GLOB], &tmp);
		opt_noglob = keep;
		for (i = 0; i < tmp.n; i++)
			if (access(tmp.v[i], F_OK) == 0)
				strv_push(out, xstrdup(tmp.v[i]));
		strv_free(&tmp);
	}
	if (sp->text[T_WORDS]) {
		expand_words(sp->text[T_WORDS], &tmp);
		for (i = 0; i < tmp.n; i++)
			offer(tmp.v[i], word, out);
		strv_free(&tmp);
	}
	run_hook(sp, cmd, word, prev, out, again);
	if (sp->text[T_FILTER]) {
		struct sbuf b = { 0 };
		const char *p = sp->text[T_FILTER];
		int not = *p == '!';
		for (p += not; *p; p++) {
			if (*p == '\\' && p[1] == '&')
				sb_putc(&b, *++p);
			else if (*p == '&')
				sb_puts(&b, word);
			else
				sb_putc(&b, *p);
		}
		for (i = k = 0; i < out->n; i++) {
			if (glob_match(b.s ? b.s : "", out->v[i]) != not)
				free(out->v[i]);
			else
				out->v[k++] = out->v[i];
		}
		out->n = k;
		free(b.s);
	}
	if (sp->text[T_PREFIX] || sp->text[T_SUFFIX])
		for (i = 0; i < out->n; i++) {
			struct sbuf b = { 0 };
			if (sp->text[T_PREFIX])
				sb_puts(&b, sp->text[T_PREFIX]);
			sb_puts(&b, out->v[i]);
			if (sp->text[T_SUFFIX])
				sb_puts(&b, sp->text[T_SUFFIX]);
			free(out->v[i]);
			out->v[i] = sb_take(&b);
		}
	if ((sp->opts & O_PLUSDIRS) || (!out->n && (sp->opts & O_DIRNAMES)))
		complete_files(word, 1, out);
	if (!out->n && (sp->opts & O_DEFAULT))
		complete_files(word, 0, out);
}

static struct spec *spec_find(const char *name)
{
	int i;
	for (i = 0; i < nspecs; i++)
		if (!strcmp(specs[i].name, name))
			return &specs[i];
	return NULL;
}

static void spec_free(struct spec *sp)
{
	int i;
	free(sp->name);
	for (i = 0; i < T_COUNT; i++)
		free(sp->text[i]);
}

static void spec_copy(struct spec *to, const struct spec *from, const char *name)
{
	int i;
	*to = *from;
	to->name = xstrdup(name);
	for (i = 0; i < T_COUNT; i++)
		to->text[i] = from->text[i] ? xstrdup(from->text[i]) : NULL;
}

static void spec_drop(struct spec *sp)
{
	int i = sp - specs;
	spec_free(sp);
	memmove(&specs[i], &specs[i + 1], (nspecs - i - 1) * sizeof *specs);
	nspecs--;
}

static void spec_print(const struct spec *sp, int compopt)
{
	int i;
	char *q;
	printf(compopt ? "compopt" : "complete");
	for (i = 0; options[i].name; i++)
		if (compopt)
			printf(" %co %s", sp->opts & options[i].bit ? '-' : '+', options[i].name);
		else if (sp->opts & options[i].bit)
			printf(" -o %s", options[i].name);
	for (i = 0; !compopt && i < A_COUNT; i++)
		if ((sp->acts >> i & 1) && actions[i].letter)
			printf(" -%c", actions[i].letter);
	for (i = 0; !compopt && i < A_COUNT; i++)
		if ((sp->acts >> i & 1) && !actions[i].letter)
			printf(" -A %s", actions[i].name);
	for (i = 0; !compopt && i < T_COUNT; i++) {
		if (!sp->text[i])
			continue;
		q = i == T_FUNC ? shell_quote(sp->text[i]) : single_quote(sp->text[i]);
		printf(" -%c %s", text_letters[i], q);
		free(q);
	}
	if (!*sp->name)
		printf(" -E\n");
	else if (*sp->name == '\001')
		printf(" -%c\n", sp->name[1]);
	else
		printf(" %s\n", q = shell_quote(sp->name)), free(q);
}

static int set_option(const char *who, const char *name, int on, struct spec *sp, int *off)
{
	int i;
	(void)who;
	for (i = 0; options[i].name; i++)
		if (!strcmp(options[i].name, name)) {
			if (on)
				sp->opts |= options[i].bit;
			else
				*off |= options[i].bit;
		}
	return 0;
}

static int parse_spec(int argc, char **argv, struct spec *sp, int *mode, struct strv *special)
{
	const char *c, *val, *at;
	int i, k, off = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--"))
			return i + 1;
		for (c = argv[i] + 1; *c; c++) {
			for (k = 0; k < A_COUNT && actions[k].letter != *c; k++)
				;
			if (k < A_COUNT) {
				sp->acts |= 1u << k;
				continue;
			}
			if (mode && (*c == 'p' || *c == 'r')) {
				*mode = *c;
				continue;
			}
			if (mode && strchr("DEI", *c)) {
				strv_push(special, xstrdup(*c == 'E' ? "" : *c == 'D' ? "\001D" : "\001I"));
				continue;
			}
			at = strchr(text_letters, *c);
			if (!at && *c != 'o' && *c != 'A') {
				sherr("%s: -%c: invalid option\n", argv[0], *c);
				return -1;
			}
			val = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : NULL;
			if (!val) {
				sherr("%s: -%c: option requires an argument\n", argv[0], *c);
				return -1;
			}
			if (at) {
				free(sp->text[at - text_letters]);
				sp->text[at - text_letters] = xstrdup(val);
			} else if (*c == 'o') {
				set_option(argv[0], val, 1, sp, &off);
			} else {
				for (k = 0; k < A_COUNT && strcmp(actions[k].name, val); k++)
					;
				if (k == A_COUNT) {
					sherr("%s: %s: invalid action name\n", argv[0], val);
					return -1;
				}
				sp->acts |= 1u << k;
			}
			break;
		}
	}
	return i;
}

int b_complete(int argc, char **argv)
{
	struct spec sp = { 0 }, *old;
	struct strv names = { 0 };
	int mode = 0, i = parse_spec(argc, argv, &sp, &mode, &names), st = 0, k;
	if (i < 0) {
		st = 2;
	} else {
		for (; i < argc; i++)
			strv_push(&names, xstrdup(argv[i]));
		if (!names.n && mode == 'r') {
			while (nspecs)
				spec_drop(&specs[nspecs - 1]);
		} else if (!names.n && (mode == 'p' || argc == 1)) {
			for (k = 0; k < nspecs; k++)
				spec_print(&specs[k], 0);
		} else if (!names.n) {
			sherr("complete: usage: complete [-prDEI] [-o option] [-A action] [-GWFCXPS text] [name ...]\n");
			st = 2;
		}
		for (k = 0; k < names.n; k++) {
			old = spec_find(names.v[k]);
			if (mode && !old) {
				sherr("complete: %s: no completion specification\n", names.v[k]);
				st = 1;
			} else if (mode == 'p') {
				spec_print(old, 0);
			} else {
				if (old)
					spec_drop(old);
				if (mode == 'r')
					continue;
				specs = xrealloc(specs, (nspecs + 1) * sizeof *specs);
				spec_copy(&specs[nspecs++], &sp, names.v[k]);
			}
		}
	}
	spec_free(&sp);
	strv_free(&names);
	return st;
}

int b_compgen(int argc, char **argv)
{
	struct spec sp = { 0 };
	struct strv out = { 0 };
	int i = parse_spec(argc, argv, &sp, NULL, NULL), k, st = 2;
	if (i >= 0) {
		generate(&sp, "compgen", i < argc ? argv[i] : "", "", &out, NULL);
		for (k = 0; k < out.n; k++)
			printf("%s\n", out.v[k]);
		st = !out.n;
	}
	spec_free(&sp);
	strv_free(&out);
	return st;
}

int b_compopt(int argc, char **argv)
{
	struct spec want = { 0 }, *sp;
	struct strv names = { 0 };
	int i, off = 0, st = 0;
	const char *c;
	for (i = 1; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (argv[i][1] == 'o') {
			int on = argv[i][0] == '-';
			c = argv[i][2] ? argv[i] + 2 : i + 1 < argc ? argv[++i] : NULL;
			if (c) {
				set_option("compopt", c, on, &want, &off);
				continue;
			}
		}
		if (argv[i][1] == 'D' || argv[i][1] == 'E' || argv[i][1] == 'I') {
			strv_push(&names, xstrdup(argv[i][1] == 'E' ? "" : argv[i][1] == 'D' ? "\001D" : "\001I"));
			continue;
		}
		sherr("compopt: %s: invalid option\n", argv[i]);
		strv_free(&names);
		return 2;
	}
	for (; i < argc; i++)
		strv_push(&names, xstrdup(argv[i]));
	if (!names.n && !current) {
		sherr("compopt: not currently executing completion function\n");
		return 1;
	}
	for (i = 0; i < names.n || (!names.n && !i); i++) {
		sp = names.n ? spec_find(names.v[i]) : current;
		if (!sp) {
			sherr("compopt: %s: no completion specification\n", names.v[i]);
			st = 1;
		} else if (want.opts || off) {
			sp->opts = (sp->opts | want.opts) & ~off;
		} else {
			spec_print(sp, 1);
		}
	}
	strv_free(&names);
	return st;
}

static char *dequote(const char *s, size_t n, char *open)
{
	struct sbuf b = { 0 };
	size_t i;
	char q = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '\\' && q != '\'' && i + 1 < n && (!q || strchr("\"\\$`", s[i + 1])))
			sb_putc(&b, s[++i]);
		else if (q ? s[i] == q : s[i] == '\'' || s[i] == '"')
			q = q ? 0 : s[i];
		else
			sb_putc(&b, s[i]);
	}
	*open = q;
	return b.s ? sb_take(&b) : xstrdup("");
}

struct piece {
	size_t start, end;
};

static int is_break(char c)
{
	const char *w = var_get("COMP_WORDBREAKS");
	return c && !strchr(" \t\n'\"", c) && strchr(w ? w : "><=;|&(:", c);
}

static int pieces(const char *buf, size_t len, size_t pos, struct piece **out, int *cur)
{
	struct piece *v = NULL;
	int n = 0;
	size_t i = 0, s;
	char q;
	*cur = -1;
	for (;;) {
		while (i < len && strchr(" \t\n", buf[i])) {
			if (i == pos && *cur < 0)
				break;
			i++;
		}
		if (i == pos && *cur < 0 && (i == len || strchr(" \t\n", buf[i]))) {
			v = xrealloc(v, (n + 1) * sizeof *v);
			v[n] = (struct piece){ pos, pos };
			*cur = n++;
			if (i == len)
				break;
			i++;
			continue;
		}
		if (i >= len)
			break;
		s = i;
		if (is_break(buf[i]) || strchr("|&;()", buf[i])) {
			while (i < len && (is_break(buf[i]) || strchr("|&;()", buf[i])))
				i++;
			if (i == pos && i < len && !strchr(" \t\n", buf[i])) {
				v = xrealloc(v, (n + 2) * sizeof *v);
				v[n++] = (struct piece){ s, i };
				*cur = n;
				v[n++] = (struct piece){ pos, pos };
				continue;
			}
			if (i == pos)
				goto add;
		} else {
			for (q = 0; i < len; i++) {
				if (buf[i] == '\\' && q != '\'' && i + 1 < len)
					i++;
				else if (q ? buf[i] == q : buf[i] == '\'' || buf[i] == '"')
					q = q ? 0 : buf[i];
				else if (!q && (strchr(" \t\n|&;()", buf[i]) || is_break(buf[i])))
					break;
			}
		}
		if (*cur < 0 && pos > s && pos <= i)
			*cur = n;
add:
		v = xrealloc(v, (n + 1) * sizeof *v);
		v[n++] = (struct piece){ s, i };
	}
	*out = v;
	return n;
}

static int command_word(const char *s)
{
	static const char *const w[] = { "if", "then", "elif", "else", "while", "until", "do", "!", "{", "time", "coproc", NULL };
	int i;
	for (i = 0; w[i]; i++)
		if (!strcmp(w[i], s))
			return 1;
	return 0;
}

static void export_words(const char *buf, size_t len, size_t pos, const struct piece *v, int from, int to, int cur)
{
	struct sbuf b = { 0 };
	char num[24];
	int i;
	arr_clear("COMP_WORDS", 1);
	for (i = from; i < to; i++) {
		b.len = 0;
		sb_put(&b, buf + v[i].start, v[i].end - v[i].start);
		arr_set("COMP_WORDS", i - from, NULL, b.s, 0);
	}
	snprintf(num, sizeof num, "%d", cur - from);
	var_set("COMP_CWORD", num, 0);
	b.len = 0;
	sb_put(&b, buf + v[from].start, len - v[from].start);
	var_set("COMP_LINE", b.s, 0);
	for (len = v[from].start, i = 0; len < pos; len++)
		i += (buf[len] & 0xC0) != 0x80;
	snprintf(num, sizeof num, "%d", i);
	var_set("COMP_POINT", num, 0);
	var_set("COMP_TYPE", "9", 0);
	var_set("COMP_KEY", "9", 0);
	free(b.s);
}

static void by_spec(struct spec *found, const char *cmd, const char *word, const char *prev, struct compl *c)
{
	static const char *const vars[] = { "COMP_WORDS", "COMP_CWORD", "COMP_LINE", "COMP_POINT", "COMP_TYPE", "COMP_KEY" };
	struct spec sp, *outer = current;
	size_t i;
	spec_copy(&sp, found, found->name);
	current = &sp;
	generate(&sp, cmd, word, prev, &c->v, &c->again);
	current = outer;
	c->nospace = (sp.opts & O_NOSPACE) != 0;
	c->nosort = (sp.opts & O_NOSORT) != 0;
	c->files = ((sp.opts & (O_FILENAMES | O_DIRNAMES | O_PLUSDIRS)) || (sp.acts & (1u << A_FILE | 1u << A_DIR))) &&
		   !(sp.opts & O_NOQUOTE);
	if (!c->v.n && !c->again && (sp.opts & O_DEFAULT))
		c->files = 1;
	spec_free(&sp);
	for (i = 0; i < sizeof vars / sizeof *vars; i++)
		var_unset(vars[i]);
}

void complete_at(const char *buf, size_t len, size_t pos, struct compl *c)
{
	struct piece *v;
	struct spec *sp = NULL;
	char *word, *cmd = NULL, *prev = NULL, *s, q;
	int n, cur, from, to, i, tries = 0;
	const char *d;

	memset(c, 0, sizeof *c);
	n = pieces(buf, len, pos, &v, &cur);
	for (from = cur; from > 0; from--) {
		char ch = buf[v[from - 1].start];
		if (strchr("|&;(", ch) || (strchr("{", ch) && v[from - 1].end - v[from - 1].start == 1))
			break;
	}
	for (to = cur + 1; to < n && !strchr("|&;)", buf[v[to].start]); to++)
		;
	while (from < cur) {
		s = xstrndup(buf + v[from].start, v[from].end - v[from].start);
		i = command_word(s);
		if (!i && from + 1 < cur && is_name(s) && buf[v[from + 1].start] == '=') {
			from += from + 2 < cur && v[from + 1].end == v[from + 2].start ? 3 : 2;
			i = 2;
		}
		free(s);
		if (!i)
			break;
		from += i == 1;
	}
	word = dequote(buf + v[cur].start, pos - v[cur].start, &q);
	c->start = v[cur].start;
	c->quote = q;
	d = buf + c->start;
	if (pos > c->start && q != '\'' && (d = memchr(d, '$', pos - c->start)) && !memchr(d, '/', buf + pos - d)) {
		int brace;
		while ((s = strchr(d + 1, '$')) && s < buf + pos)
			d = s;
		brace = d + 2 <= buf + pos && d[1] == '{';
		s = xstrndup(d + 1 + brace, buf + pos - d - 1 - brace);
		if (!*s || name_len(s) == (int)strlen(s)) {
			act(A_VARIABLE, s, &c->v);
			c->start = d + 1 + brace - buf;
			c->raw = 1;
			c->close = brace ? '}' : 0;
			c->quote = 0;
			free(s);
			goto out;
		}
		free(s);
	}
	if (*word == '~' && !strchr(word, '/') && !q) {
		act(A_USER, word + 1, &c->v);
		c->start++;
		c->raw = 1;
		c->close = '/';
		goto out;
	}
	if (cur > 0 && from == cur && cur < n && strchr("<>", buf[v[cur - 1].start])) {
		complete_files(word, 0, &c->v);
		c->files = 1;
		goto out;
	}
	if (from >= cur) {
		sp = *word ? NULL : cur == 0 && n == 1 ? spec_find("") : NULL;
		if (!sp)
			sp = spec_find("\001I");
		if (sp) {
			by_spec(sp, "", word, "", c);
		} else if (*word || !option_shopt("no_empty_cmd_completion")) {
			commands(word, &c->v);
			c->files = 1;
		}
		goto out;
	}
	cmd = dequote(buf + v[from].start, v[from].end - v[from].start, &q);
	prev = dequote(buf + v[cur - 1].start, v[cur - 1].end - v[cur - 1].start, &q);
	if (option_shopt("progcomp") && !strchr("<>", buf[v[cur - 1].start])) {
		do {
			c->again = 0;
			sp = spec_find(cmd);
			if (!sp && (d = strrchr(cmd, '/')))
				sp = spec_find(d + 1);
			if (!sp)
				sp = spec_find("\001D");
			if (!sp)
				break;
			strv_free(&c->v);
			export_words(buf, len, pos, v, from, to, cur);
			by_spec(sp, cmd, word, prev, c);
		} while (c->again && tries++ < 4);
		if (sp)
			goto out;
		struct sbuf k = { 0 };
		sb_putc(&k, ' ');
		sb_puts(&k, cmd);
		sb_putc(&k, ' ');
		for (i = 0; i < (int)(sizeof usual / sizeof *usual) && *word != '-'; i++)
			if (strstr(usual[i].cmds, k.s))
				act(usual[i].act, word, &c->v);
		free(k.s);
		c->files = 1;
	}
	if (!c->v.n) {
		complete_files(word, 0, &c->v);
		c->files = 1;
	}
out:
	free(word);
	free(cmd);
	free(prev);
	free(v);
}
