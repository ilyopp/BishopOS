#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <regex.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/wait.h>

enum { F_NUM = 1, F_STR = 2, F_STRNUM = 4 };

typedef struct {
	int f;
	double n;
	char *s;
} val;

static const val UNINIT = { F_NUM | F_STR | F_STRNUM, 0, NULL };

struct sbuf {
	char *s;
	size_t len, cap;
};

struct strlist {
	char **v;
	int n, cap;
};

struct elem {
	char *key;
	val v;
	unsigned h;
	struct elem *hnext, *prev, *next;
};

struct arr {
	struct elem **tab, *first, *last;
	size_t size, count;
};

enum { K_UNTYPED, K_SCALAR, K_ARRAY };

struct var {
	int kind;
	val v;
	struct arr *arr;
	struct var *ref, *pend;
};

enum {
	V_NR, V_FNR, V_NF, V_FS, V_OFS, V_ORS, V_RS, V_FILENAME, V_SUBSEP, V_RSTART, V_RLENGTH, V_CONVFMT, V_OFMT,
	V_ENVIRON, V_ARGC, V_ARGV, V_SPECIALS
};

static const char *special_names[] = { "NR",	 "FNR",	    "NF",      "FS",	  "OFS",  "ORS",  "RS",	  "FILENAME",
				       "SUBSEP", "RSTART",  "RLENGTH", "CONVFMT", "OFMT", "ENVIRON", "ARGC", "ARGV" };

enum {
	T_EOF = 256, T_NL, T_NUM, T_STR, T_ERE, T_FUNC_NAME, T_NAME, T_BUILTIN, T_BEGIN, T_END, T_FUNCTION, T_IF, T_ELSE,
	T_WHILE, T_FOR, T_DO, T_BREAK, T_CONTINUE, T_NEXT, T_NEXTFILE, T_EXIT, T_RETURN, T_DELETE, T_IN, T_GETLINE,
	T_PRINT, T_PRINTF, T_ADD_ASSIGN, T_SUB_ASSIGN, T_MUL_ASSIGN, T_DIV_ASSIGN, T_MOD_ASSIGN, T_POW_ASSIGN, T_OR,
	T_AND, T_NOMATCH, T_EQ, T_LE, T_GE, T_NE, T_INCR, T_DECR, T_APPEND
};

static const struct {
	const char *name;
	int t;
} keywords[] = { { "BEGIN", T_BEGIN },
		 { "END", T_END },
		 { "function", T_FUNCTION },
		 { "func", T_FUNCTION },
		 { "if", T_IF },
		 { "else", T_ELSE },
		 { "while", T_WHILE },
		 { "for", T_FOR },
		 { "do", T_DO },
		 { "break", T_BREAK },
		 { "continue", T_CONTINUE },
		 { "next", T_NEXT },
		 { "nextfile", T_NEXTFILE },
		 { "exit", T_EXIT },
		 { "return", T_RETURN },
		 { "delete", T_DELETE },
		 { "in", T_IN },
		 { "getline", T_GETLINE },
		 { "print", T_PRINT },
		 { "printf", T_PRINTF } };

enum {
	B_LENGTH, B_SUBSTR, B_INDEX, B_SPLIT, B_SUB, B_GSUB, B_MATCH, B_SPRINTF, B_SIN, B_COS, B_ATAN2, B_EXP, B_LOG,
	B_SQRT, B_INT, B_RAND, B_SRAND, B_TOLOWER, B_TOUPPER, B_SYSTEM, B_CLOSE, B_FFLUSH, B_SYSTIME, B_STRFTIME
};

static const char *builtin_names[] = { "length", "substr", "index",   "split",   "sub",	 "gsub",   "match",  "sprintf",
				       "sin",	 "cos",	   "atan2",   "exp",	 "log",	 "sqrt",   "int",    "rand",
				       "srand",	 "tolower", "toupper", "system", "close", "fflush", "systime", "strftime" };

struct tok {
	int t, line, id;
	double num;
	char *s;
	const char *at;
};

enum {
	N_NUM, N_STR, N_REGEX, N_VAR, N_FIELD, N_INDEX, N_ASSIGN, N_COND, N_AND, N_OR, N_NOT, N_IN, N_MATCH, N_CMP,
	N_CONCAT, N_BINARY, N_UMINUS, N_UPLUS, N_PREINC, N_PREDEC, N_POSTINC, N_POSTDEC, N_CALL, N_BUILTIN, N_GETLINE,
	N_GROUP, S_BLOCK, S_EXPR, S_PRINT, S_PRINTF, S_IF, S_WHILE, S_DO, S_FOR, S_FORIN, S_BREAK, S_CONTINUE, S_NEXT,
	S_NEXTFILE, S_EXIT, S_RETURN, S_DELETE
};

struct node {
	int type, op, local;
	struct node *a, *b, *c, *d, *next;
	double num;
	char *str;
	struct regex *re;
};

struct func {
	char *name, **params;
	int nparams;
	struct node *body;
};

enum { I_BEGIN, I_MAIN, I_END };

struct item {
	int kind, in_range;
	struct node *pat, *pat2, *action;
	struct item *next;
};

struct input {
	int fd, eof;
	char *buf;
	size_t len, pos, cap;
};

struct stream {
	char *name;
	int cmd;
	FILE *out;
	struct input *in;
	pid_t pid;
	struct stream *next;
};

enum { C_NORMAL, C_BREAK, C_CONTINUE, C_RETURN };
enum { J_NEXT = 1, J_EXIT };

static struct var **globals;
static char **global_names;
static int nglobals, globals_cap;
static struct var *frame;
static int depth;
static struct func *funcs;
static int nfuncs;
static struct item *items, **items_tail = &items;
static struct tok *toks;
static int ntoks, toks_cap, pos;
static char **cur_params;
static int cur_nparams, no_gt;
static char *rec, *rec_fs;
static size_t reclen, reccap;
static char **fld;
static int nf, fldcap, fields_ok = 1, rec_ok = 1;
static struct input stdin_in, *cur_in;
static int argi = 1, opened_any, phase, exit_code;
static struct stream *streams;
static jmp_buf jb;
static val retval = { F_NUM | F_STR | F_STRNUM, 0, NULL };
static unsigned long long rstate;
static double seed;
static struct {
	char *src;
	struct regex *re;
} rcache[32];
static int rnext;

static void flush_all(void);

static void fatal(const char *fmt, ...)
{
	va_list ap;
	flush_all();
	fputs("awk: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(2);
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		fatal("out of memory");
	return p;
}

static void *xrealloc(void *p, size_t n)
{
	if (!(p = realloc(p, n ? n : 1)))
		fatal("out of memory");
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

static void sb_add(struct sbuf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap)
		b->s = xrealloc(b->s, b->cap = (b->len + n + 1) * 2);
	memcpy(b->s + b->len, s, n);
	b->s[b->len += n] = 0;
}

static void sb_addc(struct sbuf *b, char c)
{
	sb_add(b, &c, 1);
}

static char *sb_take(struct sbuf *b)
{
	char *r = b->s ? b->s : xstrdup("");
	b->s = NULL;
	b->len = b->cap = 0;
	return r;
}

static void sl_add(struct strlist *l, const char *s, size_t n)
{
	if (l->n == l->cap)
		l->v = xrealloc(l->v, (l->cap = l->cap * 2 + 16) * sizeof *l->v);
	l->v[l->n] = xmalloc(n + 1);
	memcpy(l->v[l->n], s, n);
	l->v[l->n++][n] = 0;
}

static const char *num_end(const char *s)
{
	const char *p = s, *d;
	if (*p == '+' || *p == '-')
		p++;
	d = p;
	while (isdigit((unsigned char)*p))
		p++;
	if (*p == '.')
		for (p++; isdigit((unsigned char)*p);)
			p++;
	if (p == d || (p == d + 1 && *d == '.'))
		return s;
	if (*p == 'e' || *p == 'E') {
		const char *e = p + 1;
		if (*e == '+' || *e == '-')
			e++;
		if (isdigit((unsigned char)*e)) {
			while (isdigit((unsigned char)*e))
				e++;
			p = e;
		}
	}
	return p;
}

static double str2num(const char *s)
{
	char buf[128];
	const char *e;
	while (*s == ' ' || *s == '\t' || *s == '\n')
		s++;
	e = num_end(s);
	if (e == s)
		return 0;
	if (e - s >= (long)sizeof buf)
		return strtod(s, NULL);
	memcpy(buf, s, e - s);
	buf[e - s] = 0;
	return strtod(buf, NULL);
}

static int numeric_str(const char *s)
{
	const char *e;
	while (*s == ' ' || *s == '\t' || *s == '\n')
		s++;
	if ((e = num_end(s)) == s)
		return 0;
	while (*e == ' ' || *e == '\t' || *e == '\n')
		e++;
	return !*e;
}

static val mknum(double n)
{
	val v = { F_NUM, n, NULL };
	return v;
}

static val mkstr_own(char *s)
{
	val v = { F_STR, 0, s };
	return v;
}

static val mkstr(const char *s)
{
	return mkstr_own(xstrdup(s));
}

static val mkstrnum(const char *s, size_t n)
{
	val v = { F_STR, 0, xmalloc(n + 1) };
	memcpy(v.s, s, n);
	v.s[n] = 0;
	if (numeric_str(v.s)) {
		v.f |= F_NUM | F_STRNUM;
		v.n = str2num(v.s);
	}
	return v;
}

static void vfree(val *v)
{
	free(v->s);
	v->s = NULL;
}

static val vcopy(const val *v)
{
	val r = *v;
	if (v->s)
		r.s = xstrdup(v->s);
	return r;
}

static double num(const val *v)
{
	return v->f & F_NUM ? v->n : v->s ? str2num(v->s) : 0;
}

static const char *fmtnum(double n, const char *fmt, char *buf)
{
	if (isnan(n))
		return signbit(n) ? "-nan" : "nan";
	if (isinf(n))
		return n < 0 ? "-inf" : "inf";
	if (n == floor(n)) {
		if (fabs(n) < 1e18)
			snprintf(buf, 512, "%lld", (long long)n);
		else
			snprintf(buf, 512, "%.0f", n);
	} else
		snprintf(buf, 512, fmt, n);
	return buf;
}

static const char *fmtvar(int idx)
{
	val *v = &globals[idx]->v;
	return v->f & F_STR && v->s && *v->s ? v->s : "%.6g";
}

static const char *str(const val *v, char *buf)
{
	if (v->f & F_STR)
		return v->s ? v->s : "";
	return fmtnum(v->n, fmtvar(V_CONVFMT), buf);
}

static const char *outstr(const val *v, char *buf)
{
	if (v->f & F_STR)
		return v->s ? v->s : "";
	return fmtnum(v->n, fmtvar(V_OFMT), buf);
}

static const char *gstr(int idx, char *buf)
{
	return str(&globals[idx]->v, buf);
}

static int truth(const val *v)
{
	if (v->f & F_STRNUM || !(v->f & F_STR))
		return v->n != 0;
	return v->s && *v->s;
}

static int is_numeric(const val *v)
{
	return v->f & F_STRNUM || !(v->f & F_STR);
}

static unsigned hash(const char *s)
{
	unsigned h = 2166136261u;
	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static struct elem *alookup(struct arr *a, const char *key, int create)
{
	unsigned h = hash(key);
	struct elem *e;
	if (a->size)
		for (e = a->tab[h % a->size]; e; e = e->hnext)
			if (e->h == h && !strcmp(e->key, key))
				return e;
	if (!create)
		return NULL;
	if (a->count >= a->size) {
		free(a->tab);
		a->size = a->size * 2 + 16;
		a->tab = xmalloc(a->size * sizeof *a->tab);
		memset(a->tab, 0, a->size * sizeof *a->tab);
		for (e = a->first; e; e = e->next) {
			e->hnext = a->tab[e->h % a->size];
			a->tab[e->h % a->size] = e;
		}
	}
	e = xmalloc(sizeof *e);
	e->key = xstrdup(key);
	e->v = UNINIT;
	e->h = h;
	e->hnext = a->tab[h % a->size];
	a->tab[h % a->size] = e;
	e->prev = a->last;
	e->next = NULL;
	if (a->last)
		a->last->next = e;
	else
		a->first = e;
	a->last = e;
	a->count++;
	return e;
}

static void adelete(struct arr *a, const char *key)
{
	struct elem *e = alookup(a, key, 0), **pp;
	if (!e)
		return;
	for (pp = &a->tab[e->h % a->size]; *pp != e; pp = &(*pp)->hnext)
		;
	*pp = e->hnext;
	if (e->prev)
		e->prev->next = e->next;
	else
		a->first = e->next;
	if (e->next)
		e->next->prev = e->prev;
	else
		a->last = e->prev;
	a->count--;
	free(e->key);
	vfree(&e->v);
	free(e);
}

static void aclear(struct arr *a)
{
	struct elem *e, *n;
	for (e = a->first; e; e = n) {
		n = e->next;
		free(e->key);
		vfree(&e->v);
		free(e);
	}
	free(a->tab);
	memset(a, 0, sizeof *a);
}

static struct var *new_var(void)
{
	struct var *v = xmalloc(sizeof *v);
	memset(v, 0, sizeof *v);
	v->v = UNINIT;
	return v;
}

static int global_index(const char *name)
{
	int i;
	for (i = 0; i < nglobals; i++)
		if (!strcmp(global_names[i], name))
			return i;
	if (nglobals == globals_cap) {
		globals_cap = globals_cap * 2 + 64;
		globals = xrealloc(globals, globals_cap * sizeof *globals);
		global_names = xrealloc(global_names, globals_cap * sizeof *global_names);
	}
	globals[nglobals] = new_var();
	global_names[nglobals] = xstrdup(name);
	return nglobals++;
}

static struct var *resolve(struct var *v)
{
	while (v->ref)
		v = v->ref;
	return v;
}

static struct arr *get_arr(struct var *v)
{
	v = resolve(v);
	if (v->kind == K_ARRAY)
		return v->arr;
	if (v->kind == K_SCALAR)
		fatal("can't use scalar as array");
	if (v->pend) {
		struct var *t = v->pend;
		struct arr *a = get_arr(t);
		v->ref = t;
		v->pend = NULL;
		return a;
	}
	v->kind = K_ARRAY;
	v->arr = xmalloc(sizeof *v->arr);
	memset(v->arr, 0, sizeof *v->arr);
	return v->arr;
}

static void set_num(int idx, double n)
{
	struct var *v = globals[idx];
	vfree(&v->v);
	v->v = mknum(n);
	v->kind = K_SCALAR;
}

static void set_str(int idx, const char *s)
{
	struct var *v = globals[idx];
	vfree(&v->v);
	v->v = mkstr(s);
	v->kind = K_SCALAR;
}

static char *unescape(const char *p, size_t n, int regex)
{
	struct sbuf b = { 0 };
	const char *e = p + n;
	while (p < e) {
		char c;
		if (*p != '\\' || p + 1 >= e) {
			sb_addc(&b, *p++);
			continue;
		}
		switch (*++p) {
		case 'n': c = '\n'; break;
		case 't': c = '\t'; break;
		case 'r': c = '\r'; break;
		case 'a': c = 7; break;
		case 'b': c = 8; break;
		case 'f': c = 12; break;
		case 'v': c = 11; break;
		case '/': c = '/'; break;
		case '"': c = '"'; break;
		case '\\':
			if (regex)
				sb_addc(&b, '\\');
			c = '\\';
			break;
		default:
			if (*p >= '0' && *p <= '7') {
				int k, o = 0;
				for (k = 0; k < 3 && p < e && *p >= '0' && *p <= '7'; k++)
					o = o * 8 + *p++ - '0';
				sb_addc(&b, (char)o);
				continue;
			}
			sb_addc(&b, '\\');
			c = *p;
		}
		sb_addc(&b, c);
		p++;
	}
	return sb_take(&b);
}

static struct regex *dyn_re(const char *s)
{
	int i;
	struct regex *re;
	for (i = 0; i < 32; i++)
		if (rcache[i].src && !strcmp(rcache[i].src, s))
			return rcache[i].re;
	if (!(re = rx_compile(s, RX_EXTENDED)))
		fatal("bad regular expression: %s", s);
	i = rnext++ % 32;
	if (rcache[i].src) {
		free(rcache[i].src);
		rx_free(rcache[i].re);
	}
	rcache[i].src = xstrdup(s);
	rcache[i].re = re;
	return re;
}

static void push_tok(struct tok *k)
{
	if (ntoks == toks_cap)
		toks = xrealloc(toks, (toks_cap = toks_cap * 2 + 256) * sizeof *toks);
	toks[ntoks++] = *k;
}

static int regex_allowed(void)
{
	int t = ntoks ? toks[ntoks - 1].t : T_NL;
	return t != T_NUM && t != T_STR && t != T_NAME && t != T_BUILTIN && t != ')' && t != ']' && t != T_INCR &&
	       t != T_DECR && t != '$';
}

static void lex_error(int line, const char *msg)
{
	fatal("line %d: %s", line, msg);
}

static void lex(const char *p)
{
	static const char *two[] = { "+=", "-=", "*=", "/=", "%=", "^=", "||", "&&", "!~", "==", "<=", ">=", "!=", "++", "--", ">>", "**" };
	static const int twot[] = { T_ADD_ASSIGN, T_SUB_ASSIGN, T_MUL_ASSIGN, T_DIV_ASSIGN, T_MOD_ASSIGN, T_POW_ASSIGN,
				    T_OR,	  T_AND,	T_NOMATCH,    T_EQ,	    T_LE,	  T_GE,
				    T_NE,	  T_INCR,	T_DECR,	      T_APPEND,	    '^' };
	int line = 1;
	for (;;) {
		struct tok k = { 0 };
		size_t i;
		for (;;) {
			if (*p == ' ' || *p == '\t' || *p == '\r')
				p++;
			else if (*p == '\\' && (p[1] == '\n' || (p[1] == '\r' && p[2] == '\n'))) {
				p += p[1] == '\r' ? 3 : 2;
				line++;
			} else if (*p == '#')
				while (*p && *p != '\n')
					p++;
			else
				break;
		}
		k.line = line;
		k.at = p;
		if (!*p) {
			k.t = T_EOF;
			push_tok(&k);
			return;
		}
		if (*p == '\n') {
			int prev = ntoks ? toks[ntoks - 1].t : T_NL;
			p++;
			line++;
			if (prev == T_NL || prev == '{' || prev == T_AND || prev == T_OR || prev == ',' || prev == T_DO ||
			    prev == T_ELSE || prev == ';')
				continue;
			k.t = T_NL;
			push_tok(&k);
			continue;
		}
		if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
			const char *e = num_end(p);
			char buf[128];
			snprintf(buf, sizeof buf, "%.*s", (int)(e - p), p);
			k.t = T_NUM;
			k.num = strtod(buf, NULL);
			p = e;
			push_tok(&k);
			continue;
		}
		if (isalpha((unsigned char)*p) || *p == '_') {
			const char *b = p;
			while (isalnum((unsigned char)*p) || *p == '_')
				p++;
			k.s = xmalloc(p - b + 1);
			memcpy(k.s, b, p - b);
			k.s[p - b] = 0;
			k.t = *p == '(' ? T_FUNC_NAME : T_NAME;
			for (i = 0; i < sizeof keywords / sizeof *keywords; i++)
				if (!strcmp(k.s, keywords[i].name))
					k.t = keywords[i].t;
			for (i = 0; i < sizeof builtin_names / sizeof *builtin_names; i++)
				if (!strcmp(k.s, builtin_names[i])) {
					k.t = T_BUILTIN;
					k.id = (int)i;
				}
			push_tok(&k);
			continue;
		}
		if (*p == '"') {
			const char *b = ++p;
			while (*p && *p != '"') {
				if (*p == '\n')
					lex_error(line, "newline in string");
				if (*p == '\\' && p[1])
					p++;
				p++;
			}
			if (!*p)
				lex_error(line, "non-terminated string");
			k.t = T_STR;
			k.s = unescape(b, p - b, 0);
			p++;
			push_tok(&k);
			continue;
		}
		if (*p == '/' && regex_allowed()) {
			const char *b = ++p;
			int br = 0;
			while (*p && (br || *p != '/')) {
				if (*p == '\n')
					lex_error(line, "newline in regex");
				if (*p == '\\' && p[1]) {
					p += 2;
					continue;
				}
				if (br && *p == '[' && p[1] == ':') {
					const char *q = strstr(p + 2, ":]");
					if (q) {
						p = q + 2;
						continue;
					}
				}
				if (*p == '[' && !br) {
					br = 1;
					p++;
					if (*p == '^')
						p++;
					if (*p == ']')
						p++;
					continue;
				}
				if (*p == ']')
					br = 0;
				p++;
			}
			if (!*p)
				lex_error(line, "non-terminated regular expression");
			k.t = T_ERE;
			k.s = unescape(b, p - b, 1);
			p++;
			push_tok(&k);
			continue;
		}
		if (!strncmp(p, "**=", 3)) {
			k.t = T_POW_ASSIGN;
			p += 3;
			push_tok(&k);
			continue;
		}
		for (i = 0; i < sizeof two / sizeof *two; i++)
			if (!strncmp(p, two[i], 2))
				break;
		if (i < sizeof two / sizeof *two) {
			k.t = twot[i];
			p += 2;
		} else if (strchr("{}()[];,+-*/%^!><|?:~$=", *p))
			k.t = (unsigned char)*p++;
		else
			lex_error(line, "unexpected character");
		push_tok(&k);
	}
}

static struct tok *tk(void)
{
	return &toks[pos];
}

static void syntax(void)
{
	struct tok *k = tk();
	if (k->t == T_EOF)
		fatal("line %d: syntax error at end of program", k->line);
	fatal("line %d: syntax error near '%.*s'", k->line, (int)strcspn(k->at, "\n"), k->at);
}

static int accept(int t)
{
	if (tk()->t != t)
		return 0;
	pos++;
	return 1;
}

static void expect(int t)
{
	if (!accept(t))
		syntax();
}

static void opt_nl(void)
{
	while (tk()->t == T_NL)
		pos++;
}

static struct node *new_node(int type)
{
	struct node *n = xmalloc(sizeof *n);
	memset(n, 0, sizeof *n);
	n->type = type;
	return n;
}

static struct node *var_node(const char *name)
{
	struct node *n = new_node(N_VAR);
	int i;
	for (i = 0; i < cur_nparams; i++)
		if (!strcmp(cur_params[i], name)) {
			n->local = 1;
			n->op = i;
			return n;
		}
	n->op = global_index(name);
	return n;
}

static int func_index(const char *name)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name))
			return i;
	funcs = xrealloc(funcs, (nfuncs + 1) * sizeof *funcs);
	memset(&funcs[nfuncs], 0, sizeof *funcs);
	funcs[nfuncs].name = xstrdup(name);
	return nfuncs++;
}

static int is_lvalue(struct node *n)
{
	return n->type == N_VAR || n->type == N_FIELD || n->type == N_INDEX;
}

static struct node *expr(void);
static struct node *primary(void);
static struct node *concat_expr(void);
static struct node *unary_expr(void);
static struct node *block(void);

static struct node *expr_list(int end)
{
	struct node *head = NULL, **tail = &head;
	opt_nl();
	if (tk()->t == end)
		return NULL;
	for (;;) {
		*tail = expr();
		tail = &(*tail)->next;
		opt_nl();
		if (!accept(','))
			return head;
		opt_nl();
	}
}

static struct node *field_operand(void)
{
	struct node *n;
	if (tk()->t == T_INCR || tk()->t == T_DECR) {
		n = new_node(tk()->t == T_INCR ? N_PREINC : N_PREDEC);
		pos++;
		n->a = primary();
		if (!is_lvalue(n->a))
			syntax();
		return n;
	}
	if (accept('-')) {
		n = new_node(N_UMINUS);
		n->a = field_operand();
		return n;
	}
	return primary();
}

static struct node *opt_lvalue(void)
{
	struct node *n;
	if (accept('$')) {
		n = new_node(N_FIELD);
		n->a = field_operand();
		return n;
	}
	if (tk()->t != T_NAME)
		return NULL;
	n = var_node(tk()->s);
	pos++;
	if (accept('[')) {
		struct node *x = new_node(N_INDEX);
		x->a = n;
		x->b = expr_list(']');
		expect(']');
		return x;
	}
	return n;
}

static struct node *primary(void)
{
	struct tok *k = tk();
	struct node *n;
	switch (k->t) {
	case T_NUM:
		n = new_node(N_NUM);
		n->num = k->num;
		pos++;
		return n;
	case T_STR:
		n = new_node(N_STR);
		n->str = k->s;
		pos++;
		return n;
	case T_ERE:
		n = new_node(N_REGEX);
		n->str = k->s;
		if (!(n->re = rx_compile(k->s, RX_EXTENDED)))
			fatal("line %d: bad regular expression /%s/", k->line, k->s);
		pos++;
		return n;
	case T_INCR:
	case T_DECR:
		n = new_node(k->t == T_INCR ? N_PREINC : N_PREDEC);
		pos++;
		n->a = primary();
		if (!is_lvalue(n->a))
			syntax();
		return n;
	case '$':
		pos++;
		n = new_node(N_FIELD);
		n->a = field_operand();
		return n;
	case '-':
	case '+':
	case '!':
		return unary_expr();
	case '(': {
		int saved = no_gt;
		struct node *l;
		pos++;
		no_gt = 0;
		l = expr_list(')');
		no_gt = saved;
		expect(')');
		if (!l)
			syntax();
		if (!l->next)
			return l;
		n = new_node(N_GROUP);
		n->a = l;
		return n;
	}
	case T_NAME:
		pos++;
		n = var_node(k->s);
		if (accept('[')) {
			struct node *x = new_node(N_INDEX);
			x->a = n;
			x->b = expr_list(']');
			if (!x->b)
				syntax();
			expect(']');
			return x;
		}
		return n;
	case T_FUNC_NAME:
		pos++;
		n = new_node(N_CALL);
		n->op = func_index(k->s);
		expect('(');
		n->a = expr_list(')');
		expect(')');
		return n;
	case T_BUILTIN:
		pos++;
		n = new_node(N_BUILTIN);
		n->op = k->id;
		if (accept('(')) {
			n->a = expr_list(')');
			expect(')');
		} else if (k->id != B_LENGTH)
			syntax();
		return n;
	case T_GETLINE:
		pos++;
		n = new_node(N_GETLINE);
		n->a = opt_lvalue();
		if (accept('<')) {
			n->op = '<';
			n->b = primary();
		}
		return n;
	}
	syntax();
	return NULL;
}

static struct node *postfix_expr(void)
{
	struct node *l = primary(), *n;
	if (is_lvalue(l) && (tk()->t == T_INCR || tk()->t == T_DECR)) {
		n = new_node(tk()->t == T_INCR ? N_POSTINC : N_POSTDEC);
		pos++;
		n->a = l;
		return n;
	}
	return l;
}

static struct node *pow_expr(void)
{
	struct node *l = postfix_expr(), *n;
	if (accept('^')) {
		n = new_node(N_BINARY);
		n->op = '^';
		n->a = l;
		n->b = unary_expr();
		return n;
	}
	return l;
}

static struct node *unary_expr(void)
{
	struct node *n;
	int t = tk()->t;
	if (t == '!' || t == '-' || t == '+') {
		pos++;
		n = new_node(t == '!' ? N_NOT : t == '-' ? N_UMINUS : N_UPLUS);
		n->a = unary_expr();
		return n;
	}
	return pow_expr();
}

static struct node *binary(int type, int op, struct node *a, struct node *b)
{
	struct node *n = new_node(type);
	n->op = op;
	n->a = a;
	n->b = b;
	return n;
}

static struct node *mul_expr(void)
{
	struct node *l = unary_expr();
	while (tk()->t == '*' || tk()->t == '/' || tk()->t == '%') {
		int op = tk()->t;
		pos++;
		l = binary(N_BINARY, op, l, unary_expr());
	}
	return l;
}

static struct node *add_expr(void)
{
	struct node *l = mul_expr();
	while (tk()->t == '+' || tk()->t == '-') {
		int op = tk()->t;
		pos++;
		l = binary(N_BINARY, op, l, mul_expr());
	}
	return l;
}

static struct node *concat_expr(void)
{
	struct node *l = add_expr();
	for (;;) {
		int t = tk()->t;
		if (t != T_NUM && t != T_STR && t != T_ERE && t != T_NAME && t != T_FUNC_NAME && t != T_BUILTIN && t != '$' &&
		    t != '(' && t != T_INCR && t != T_DECR)
			return l;
		l = binary(N_CONCAT, 0, l, add_expr());
	}
}

static struct node *cmp_expr(void)
{
	struct node *l = concat_expr();
	for (;;) {
		int t = tk()->t;
		if (t == '|' && toks[pos + 1].t == T_GETLINE) {
			struct node *g = new_node(N_GETLINE);
			pos += 2;
			g->op = '|';
			g->b = l;
			g->a = opt_lvalue();
			l = g;
		} else if (t == '<' || t == T_LE || t == T_NE || t == T_EQ || t == T_GE || (t == '>' && !no_gt)) {
			pos++;
			l = binary(N_CMP, t, l, concat_expr());
		} else
			return l;
	}
}

static struct node *match_expr(void)
{
	struct node *l = cmp_expr();
	while (tk()->t == '~' || tk()->t == T_NOMATCH) {
		int op = tk()->t == '~' ? '~' : '!';
		pos++;
		l = binary(N_MATCH, op, l, cmp_expr());
	}
	return l;
}

static struct node *in_expr(void)
{
	struct node *l = match_expr(), *n;
	while (accept(T_IN)) {
		if (tk()->t != T_NAME)
			syntax();
		n = new_node(N_IN);
		n->a = l->type == N_GROUP ? l->a : l;
		n->b = var_node(tk()->s);
		pos++;
		l = n;
	}
	return l;
}

static struct node *and_expr(void)
{
	struct node *l = in_expr();
	while (accept(T_AND)) {
		opt_nl();
		l = binary(N_AND, 0, l, in_expr());
	}
	return l;
}

static struct node *or_expr(void)
{
	struct node *l = and_expr();
	while (accept(T_OR)) {
		opt_nl();
		l = binary(N_OR, 0, l, and_expr());
	}
	return l;
}

static struct node *ternary(void)
{
	struct node *c = or_expr(), *n;
	if (!accept('?'))
		return c;
	n = new_node(N_COND);
	n->a = c;
	opt_nl();
	n->b = expr();
	opt_nl();
	expect(':');
	opt_nl();
	n->c = expr();
	return n;
}

static struct node *expr(void)
{
	struct node *l = ternary();
	int t = tk()->t;
	if (is_lvalue(l) && (t == '=' || (t >= T_ADD_ASSIGN && t <= T_POW_ASSIGN))) {
		pos++;
		opt_nl();
		return binary(N_ASSIGN, t, l, expr());
	}
	return l;
}

static void end_simple(void)
{
	int t = tk()->t;
	if (t == ';' || t == T_NL)
		pos++;
	else if (t != '}' && t != T_EOF)
		syntax();
}

static int print_end(int t)
{
	return t == ';' || t == T_NL || t == '}' || t == '>' || t == T_APPEND || t == '|' || t == T_EOF;
}

static struct node *simple_stmt(void)
{
	struct node *n;
	int t = tk()->t;
	switch (t) {
	case T_PRINT:
	case T_PRINTF: {
		int saved = no_gt;
		struct node **tail;
		n = new_node(t == T_PRINT ? S_PRINT : S_PRINTF);
		pos++;
		no_gt = 1;
		if (!print_end(tk()->t)) {
			tail = &n->a;
			for (;;) {
				*tail = expr();
				tail = &(*tail)->next;
				if (!accept(','))
					break;
				opt_nl();
			}
			if (n->a->type == N_GROUP && !n->a->next)
				n->a = n->a->a;
		}
		if (tk()->t == '>' || tk()->t == T_APPEND || tk()->t == '|') {
			n->op = tk()->t;
			pos++;
			n->b = concat_expr();
		}
		no_gt = saved;
		if (t == T_PRINTF && !n->a)
			syntax();
		return n;
	}
	case T_NEXT:
	case T_NEXTFILE:
	case T_BREAK:
	case T_CONTINUE:
		pos++;
		return new_node(t == T_NEXT ? S_NEXT : t == T_NEXTFILE ? S_NEXTFILE : t == T_BREAK ? S_BREAK : S_CONTINUE);
	case T_EXIT:
	case T_RETURN:
		pos++;
		n = new_node(t == T_EXIT ? S_EXIT : S_RETURN);
		if (tk()->t != ';' && tk()->t != T_NL && tk()->t != '}' && tk()->t != T_EOF)
			n->a = expr();
		return n;
	case T_DELETE:
		pos++;
		if (tk()->t != T_NAME)
			syntax();
		n = new_node(S_DELETE);
		n->a = var_node(tk()->s);
		pos++;
		if (accept('[')) {
			n->b = expr_list(']');
			expect(']');
		}
		return n;
	}
	n = new_node(S_EXPR);
	n->a = expr();
	return n;
}

static struct node *stmt(void)
{
	struct node *n;
	int save;
	switch (tk()->t) {
	case '{':
		return block();
	case ';':
		pos++;
		return NULL;
	case T_IF:
		pos++;
		n = new_node(S_IF);
		expect('(');
		n->a = expr();
		expect(')');
		opt_nl();
		n->b = stmt();
		save = pos;
		while (tk()->t == T_NL || tk()->t == ';')
			pos++;
		if (accept(T_ELSE)) {
			opt_nl();
			n->c = stmt();
		} else
			pos = save;
		return n;
	case T_WHILE:
		pos++;
		n = new_node(S_WHILE);
		expect('(');
		n->a = expr();
		expect(')');
		if (accept(';'))
			return n;
		opt_nl();
		n->b = stmt();
		return n;
	case T_DO:
		pos++;
		n = new_node(S_DO);
		opt_nl();
		n->a = stmt();
		while (tk()->t == T_NL || tk()->t == ';')
			pos++;
		expect(T_WHILE);
		expect('(');
		n->b = expr();
		expect(')');
		end_simple();
		return n;
	case T_FOR:
		pos++;
		expect('(');
		if (tk()->t == T_NAME && toks[pos + 1].t == T_IN && toks[pos + 2].t == T_NAME && toks[pos + 3].t == ')') {
			n = new_node(S_FORIN);
			n->a = var_node(tk()->s);
			n->b = var_node(toks[pos + 2].s);
			pos += 4;
		} else {
			n = new_node(S_FOR);
			if (tk()->t != ';')
				n->a = simple_stmt();
			expect(';');
			opt_nl();
			if (tk()->t != ';')
				n->b = expr();
			expect(';');
			opt_nl();
			if (tk()->t != ')')
				n->c = simple_stmt();
			expect(')');
		}
		if (accept(';'))
			return n;
		opt_nl();
		n->d = stmt();
		return n;
	}
	n = simple_stmt();
	end_simple();
	return n;
}

static struct node *block(void)
{
	struct node *n = new_node(S_BLOCK), **tail = &n->a, *s;
	expect('{');
	for (;;) {
		while (tk()->t == T_NL || tk()->t == ';')
			pos++;
		if (accept('}'))
			return n;
		if ((s = stmt())) {
			*tail = s;
			tail = &s->next;
		}
	}
}

static void add_item(int kind, struct node *pat, struct node *pat2, struct node *action)
{
	struct item *it = xmalloc(sizeof *it);
	memset(it, 0, sizeof *it);
	it->kind = kind;
	it->pat = pat;
	it->pat2 = pat2;
	it->action = action;
	*items_tail = it;
	items_tail = &it->next;
}

static void parse_program(void)
{
	int i;
	for (;;) {
		while (tk()->t == T_NL || tk()->t == ';')
			pos++;
		switch (tk()->t) {
		case T_EOF:
			for (i = 0; i < nfuncs; i++)
				if (!funcs[i].body)
					fatal("calling undefined function %s", funcs[i].name);
			return;
		case T_FUNCTION: {
			int fi;
			pos++;
			if (tk()->t != T_NAME && tk()->t != T_FUNC_NAME)
				syntax();
			fi = func_index(tk()->s);
			if (funcs[fi].body)
				fatal("function %s redefined", tk()->s);
			pos++;
			expect('(');
			cur_params = NULL;
			cur_nparams = 0;
			opt_nl();
			while (tk()->t == T_NAME) {
				cur_params = xrealloc(cur_params, (cur_nparams + 1) * sizeof *cur_params);
				cur_params[cur_nparams++] = tk()->s;
				pos++;
				opt_nl();
				if (!accept(','))
					break;
				opt_nl();
			}
			expect(')');
			opt_nl();
			{
				struct node *body = block();
				funcs[fi].params = cur_params;
				funcs[fi].nparams = cur_nparams;
				funcs[fi].body = body;
			}
			cur_params = NULL;
			cur_nparams = 0;
			break;
		}
		case T_BEGIN:
		case T_END: {
			int kind = tk()->t == T_BEGIN ? I_BEGIN : I_END;
			pos++;
			opt_nl();
			add_item(kind, NULL, NULL, block());
			break;
		}
		case '{':
			add_item(I_MAIN, NULL, NULL, block());
			break;
		default: {
			struct node *p = expr(), *p2 = NULL;
			if (accept(',')) {
				opt_nl();
				p2 = expr();
			}
			add_item(I_MAIN, p, p2, tk()->t == '{' ? block() : NULL);
		}
		}
	}
}

static void flush_all(void)
{
	struct stream *s;
	fflush(stdout);
	fflush(stderr);
	for (s = streams; s; s = s->next)
		if (s->out)
			fflush(s->out);
}

static int fill(struct input *in)
{
	ssize_t n;
	if (in->eof)
		return 0;
	fflush(stdout);
	if (in->pos) {
		memmove(in->buf, in->buf + in->pos, in->len - in->pos);
		in->len -= in->pos;
		in->pos = 0;
	}
	if (in->cap - in->len < 4096)
		in->buf = xrealloc(in->buf, (in->cap = in->cap * 2 + 65536) + 1);
	do
		n = read(in->fd, in->buf + in->len, in->cap - in->len);
	while (n < 0 && errno == EINTR);
	if (n <= 0) {
		in->eof = 1;
		return 0;
	}
	in->len += (size_t)n;
	return 1;
}

static int read_record(struct input *in, char **rp, size_t *lp)
{
	char nb[512];
	const char *rs = gstr(V_RS, nb);
	size_t scan, off;
	if (!*rs) {
		for (;;) {
			while (in->pos < in->len && in->buf[in->pos] == '\n')
				in->pos++;
			if (in->pos < in->len)
				break;
			if (!fill(in))
				return 0;
		}
		scan = in->pos;
		for (;;) {
			char *p = in->buf + scan, *end = in->buf + in->len;
			while ((p = memchr(p, '\n', end - p)) && p + 1 < end && p[1] != '\n')
				p++;
			if (p && p + 1 < end) {
				*rp = in->buf + in->pos;
				*lp = p - *rp;
				in->pos = p - in->buf + 2;
				return 1;
			}
			off = (p ? (size_t)(p - in->buf) : in->len) - in->pos;
			if (!fill(in)) {
				*rp = in->buf + in->pos;
				*lp = in->len - in->pos;
				while (*lp && (*rp)[*lp - 1] == '\n')
					(*lp)--;
				in->pos = in->len;
				return 1;
			}
			scan = in->pos + off;
		}
	}
	if (!rs[1]) {
		scan = in->pos;
		for (;;) {
			char *p = memchr(in->buf + scan, *rs, in->len - scan);
			if (p) {
				*rp = in->buf + in->pos;
				*lp = p - *rp;
				in->pos = p - in->buf + 1;
				return 1;
			}
			off = in->len - in->pos;
			if (!fill(in)) {
				if (in->pos >= in->len)
					return 0;
				*rp = in->buf + in->pos;
				*lp = in->len - in->pos;
				in->pos = in->len;
				return 1;
			}
			scan = in->pos + off;
		}
	}
	/* shortcut: a regex RS reads the whole input first, fine for files, not for endless streams */
	while (fill(in))
		;
	if (in->pos >= in->len)
		return 0;
	in->buf[in->len] = 0;
	{
		struct regex *re = dyn_re(rs);
		const char *st, *en, *base = in->buf + in->pos;
		*rp = in->buf + in->pos;
		if (rx_search(re, base, base, RX_LONGEST, &st, &en) && en > st) {
			*lp = st - base;
			in->pos += en - base;
		} else {
			*lp = in->len - in->pos;
			in->pos = in->len;
		}
	}
	return 1;
}

static void split_str(const char *s, const char *fs, struct regex *re, int para, struct strlist *l)
{
	const char *p, *b, *st, *en;
	if (!re && !strcmp(fs, " ")) {
		for (p = s;;) {
			while (*p == ' ' || *p == '\t' || *p == '\n')
				p++;
			if (!*p)
				return;
			b = p;
			while (*p && *p != ' ' && *p != '\t' && *p != '\n')
				p++;
			sl_add(l, b, p - b);
		}
	}
	if (!*s)
		return;
	if (!re && !*fs) {
		for (p = s; *p; p++)
			sl_add(l, p, 1);
		return;
	}
	if (!re && !fs[1] && *fs != '\\') {
		for (b = p = s;; p++)
			if (!*p || *p == *fs || (para && *p == '\n')) {
				sl_add(l, b, p - b);
				if (!*p)
					return;
				b = p + 1;
			}
	}
	if (!re) {
		if (para) {
			char *x = xmalloc(strlen(fs) + 8);
			sprintf(x, "(%s)|\n", fs);
			re = dyn_re(x);
			free(x);
		} else
			re = dyn_re(fs);
	}
	for (b = p = s; *p && rx_search(re, s, p, RX_LONGEST, &st, &en);) {
		if (en == st) {
			if (!*st)
				break;
			p = st + 1;
			continue;
		}
		sl_add(l, b, st - b);
		b = p = en;
	}
	sl_add(l, b, strlen(b));
}

static int paragraph(void)
{
	val *v = &globals[V_RS]->v;
	return v->f & F_STR && (!v->s || !*v->s);
}

static void rebuild(void)
{
	struct sbuf b = { 0 };
	char nb[512];
	const char *ofs = gstr(V_OFS, nb);
	int i;
	for (i = 0; i < nf; i++) {
		if (i)
			sb_add(&b, ofs, strlen(ofs));
		sb_add(&b, fld[i], strlen(fld[i]));
	}
	free(rec);
	reclen = b.len;
	rec = sb_take(&b);
	reccap = reclen + 1;
	rec_ok = 1;
}

static const char *record(void)
{
	if (!rec_ok)
		rebuild();
	return rec ? rec : "";
}

static void set_record(const char *s, size_t len)
{
	char nb[512];
	const char *fs = gstr(V_FS, nb);
	if (len + 1 > reccap)
		rec = xrealloc(rec, reccap = len + 1);
	memmove(rec, s, len);
	rec[len] = 0;
	reclen = len;
	fields_ok = 0;
	rec_ok = 1;
	if (!rec_fs || strcmp(rec_fs, fs)) {
		free(rec_fs);
		rec_fs = xstrdup(fs);
	}
}

static void ensure_fields(void)
{
	struct strlist l;
	int i;
	if (fields_ok)
		return;
	for (i = 0; i < nf; i++)
		free(fld[i]);
	l.v = fld;
	l.n = 0;
	l.cap = fldcap;
	split_str(rec ? rec : "", rec_fs ? rec_fs : " ", NULL, paragraph(), &l);
	fld = l.v;
	nf = l.n;
	fldcap = l.cap;
	fields_ok = 1;
	set_num(V_NF, nf);
}

static void set_nf(int n)
{
	struct strlist l;
	if (n < 0)
		fatal("NF set to negative value");
	ensure_fields();
	while (nf > n)
		free(fld[--nf]);
	l.v = fld;
	l.n = nf;
	l.cap = fldcap;
	while (l.n < n)
		sl_add(&l, "", 0);
	fld = l.v;
	nf = l.n;
	fldcap = l.cap;
	rec_ok = 0;
}

static int field_index(double d)
{
	if (d < 0 || d > 1e7)
		fatal("trying to access out of range field %g", d);
	return (int)d;
}

static val get_field(int i)
{
	if (!i) {
		const char *r = record();
		return mkstrnum(r, reclen);
	}
	ensure_fields();
	if (i > nf)
		return UNINIT;
	return mkstrnum(fld[i - 1], strlen(fld[i - 1]));
}

static void set_field(int i, val v)
{
	char nb[512];
	if (!i) {
		char *s = xstrdup(str(&v, nb));
		set_record(s, strlen(s));
		free(s);
		vfree(&v);
		return;
	}
	ensure_fields();
	if (i > nf) {
		set_nf(i);
		set_num(V_NF, nf);
	}
	free(fld[i - 1]);
	fld[i - 1] = xstrdup(str(&v, nb));
	vfree(&v);
	rec_ok = 0;
}

static struct var *var_of(struct node *n)
{
	return resolve(n->local ? &frame[n->op] : globals[n->op]);
}

static val eval(struct node *n);
static int exec(struct node *s);

static char *subscript(struct node *l)
{
	struct sbuf b = { 0 };
	char nb[512], sb[512];
	for (; l; l = l->next) {
		val v = eval(l);
		const char *s = str(&v, nb);
		sb_add(&b, s, strlen(s));
		vfree(&v);
		if (l->next) {
			s = gstr(V_SUBSEP, sb);
			sb_add(&b, s, strlen(s));
		}
	}
	return sb_take(&b);
}

static struct regex *node_re(struct node *n)
{
	char nb[512];
	val v;
	char *s;
	struct regex *re;
	if (n->type == N_REGEX)
		return n->re;
	v = eval(n);
	s = xstrdup(str(&v, nb));
	vfree(&v);
	re = dyn_re(s);
	free(s);
	return re;
}

enum { R_NONE, R_VAR, R_FIELD, R_ELEM };

struct ref {
	int kind, field, is_nf;
	struct var *v;
	struct arr *arr;
	char *key;
};

static void resolve_ref(struct node *n, struct ref *r)
{
	memset(r, 0, sizeof *r);
	switch (n->type) {
	case N_VAR:
		r->kind = R_VAR;
		r->is_nf = !n->local && n->op == V_NF;
		r->v = var_of(n);
		if (r->v->kind == K_ARRAY)
			fatal("can't assign to an array");
		break;
	case N_FIELD: {
		val i = eval(n->a);
		r->kind = R_FIELD;
		r->field = field_index(num(&i));
		vfree(&i);
		break;
	}
	case N_INDEX:
		r->key = subscript(n->b);
		r->arr = get_arr(var_of(n->a));
		r->kind = R_ELEM;
		break;
	}
}

static val ref_get(struct ref *r)
{
	switch (r->kind) {
	case R_VAR:
		if (r->is_nf)
			ensure_fields();
		return vcopy(&r->v->v);
	case R_FIELD:
		return get_field(r->field);
	case R_ELEM:
		return vcopy(&alookup(r->arr, r->key, 1)->v);
	}
	return UNINIT;
}

static void ref_set(struct ref *r, val v)
{
	struct elem *e;
	switch (r->kind) {
	case R_VAR:
		if (r->is_nf) {
			set_nf((int)num(&v));
			vfree(&v);
			v = mknum(nf);
		}
		r->v->kind = K_SCALAR;
		vfree(&r->v->v);
		r->v->v = v;
		return;
	case R_FIELD:
		set_field(r->field, v);
		return;
	case R_ELEM:
		e = alookup(r->arr, r->key, 1);
		vfree(&e->v);
		e->v = v;
		return;
	}
	vfree(&v);
}

static int compare(const val *a, const val *b)
{
	char b1[512], b2[512];
	if (is_numeric(a) && is_numeric(b)) {
		double x = num(a), y = num(b);
		return x < y ? -1 : x > y;
	}
	return strcmp(str(a, b1), str(b, b2));
}

static double arith(int op, double x, double y)
{
	switch (op) {
	case '+': case T_ADD_ASSIGN: return x + y;
	case '-': case T_SUB_ASSIGN: return x - y;
	case '*': case T_MUL_ASSIGN: return x * y;
	case '/': case T_DIV_ASSIGN:
		if (y == 0)
			fatal("division by zero");
		return x / y;
	case '%': case T_MOD_ASSIGN:
		if (y == 0)
			fatal("division by zero in %%");
		return fmod(x, y);
	}
	return pow(x, y);
}

static int spawn(const char *cmd, int writing, pid_t *pid)
{
	int p[2];
	flush_all();
	if (pipe(p) < 0)
		return -1;
	if ((*pid = fork()) < 0) {
		close(p[0]);
		close(p[1]);
		return -1;
	}
	if (!*pid) {
		char *av[] = { "sh", "-c", (char *)cmd, NULL };
		dup2(writing ? p[0] : p[1], writing ? 0 : 1);
		close(p[0]);
		close(p[1]);
		execve("/bin/sh", av, environ);
		_exit(127);
	}
	close(writing ? p[0] : p[1]);
	fcntl(writing ? p[1] : p[0], F_SETFD, FD_CLOEXEC);
	return writing ? p[1] : p[0];
}

static struct stream *add_stream(const char *name, int cmd)
{
	struct stream *s = xmalloc(sizeof *s);
	memset(s, 0, sizeof *s);
	s->name = xstrdup(name);
	s->cmd = cmd;
	s->next = streams;
	streams = s;
	return s;
}

static FILE *out_stream(int mode, const char *name)
{
	struct stream *s;
	FILE *f;
	int fd;
	pid_t pid = 0;
	if (!strcmp(name, "/dev/stdout") || !strcmp(name, "-"))
		return stdout;
	if (!strcmp(name, "/dev/stderr"))
		return stderr;
	for (s = streams; s; s = s->next)
		if (s->out && s->cmd == (mode == '|') && !strcmp(s->name, name))
			return s->out;
	if (mode == '|') {
		if ((fd = spawn(name, 1, &pid)) < 0 || !(f = fdopen(fd, "w")))
			fatal("can't open pipe to %s", name);
	} else {
		if (!(f = fopen(name, mode == T_APPEND ? "a" : "w")))
			fatal("can't redirect to %s: %s", name, strerror(errno));
		fcntl(fileno(f), F_SETFD, FD_CLOEXEC);
	}
	s = add_stream(name, mode == '|');
	s->out = f;
	s->pid = pid;
	return f;
}

static struct input *in_stream(const char *name, int cmd)
{
	struct stream *s;
	int fd;
	pid_t pid = 0;
	for (s = streams; s; s = s->next)
		if (s->in && s->cmd == cmd && !strcmp(s->name, name))
			return s->in;
	if (!cmd && (!strcmp(name, "-") || !strcmp(name, "/dev/stdin")))
		return &stdin_in;
	fd = cmd ? spawn(name, 0, &pid) : open(name, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	s = add_stream(name, cmd);
	s->in = xmalloc(sizeof *s->in);
	memset(s->in, 0, sizeof *s->in);
	s->in->fd = fd;
	s->pid = pid;
	return s->in;
}

static int close_stream(struct stream *s)
{
	int status = 0, ws;
	if (s->out && fclose(s->out))
		status = -1;
	if (s->in) {
		close(s->in->fd);
		free(s->in->buf);
		free(s->in);
	}
	if (s->pid > 0) {
		while (waitpid(s->pid, &ws, 0) < 0)
			if (errno != EINTR) {
				ws = 0;
				break;
			}
		status = WIFEXITED(ws) ? WEXITSTATUS(ws) : 256 + WTERMSIG(ws);
	}
	free(s->name);
	free(s);
	return status;
}

static int close_named(const char *name)
{
	struct stream **pp = &streams, *s;
	int status = -1;
	while ((s = *pp))
		if (!strcmp(s->name, name)) {
			*pp = s->next;
			status = close_stream(s);
		} else
			pp = &s->next;
	return status;
}

static void assign_operand(const char *a)
{
	const char *eq = strchr(a, '=');
	char *name = xmalloc(eq - a + 1), *value;
	struct ref r;
	struct node n = { 0 };
	memcpy(name, a, eq - a);
	name[eq - a] = 0;
	value = unescape(eq + 1, strlen(eq + 1), 0);
	n.type = N_VAR;
	n.op = global_index(name);
	resolve_ref(&n, &r);
	ref_set(&r, mkstrnum(value, strlen(value)));
	free(name);
	free(value);
}

static int is_assignment(const char *a)
{
	const char *p = a;
	if (!isalpha((unsigned char)*p) && *p != '_')
		return 0;
	while (isalnum((unsigned char)*p) || *p == '_')
		p++;
	return *p == '=';
}

static void close_main(void)
{
	if (cur_in && cur_in != &stdin_in) {
		close(cur_in->fd);
		free(cur_in->buf);
		free(cur_in);
	}
	cur_in = NULL;
}

static int open_next(void)
{
	char nb[512], key[32];
	for (;;) {
		struct elem *e;
		char *a;
		int fd;
		if (argi >= (int)num(&globals[V_ARGC]->v)) {
			if (opened_any)
				return 0;
			opened_any = 1;
			cur_in = &stdin_in;
			set_num(V_FNR, 0);
			return 1;
		}
		snprintf(key, sizeof key, "%d", argi++);
		if (!(e = alookup(get_arr(globals[V_ARGV]), key, 0)))
			continue;
		a = xstrdup(str(&e->v, nb));
		if (!*a || is_assignment(a)) {
			if (*a)
				assign_operand(a);
			free(a);
			continue;
		}
		opened_any = 1;
		set_str(V_FILENAME, a);
		set_num(V_FNR, 0);
		if (!strcmp(a, "-") || !strcmp(a, "/dev/stdin")) {
			cur_in = &stdin_in;
			free(a);
			return 1;
		}
		if ((fd = open(a, O_RDONLY | O_CLOEXEC)) < 0) {
			flush_all();
			fprintf(stderr, "awk: can't open file %s: %s\n", a, strerror(errno));
			exit_code = 2;
			free(a);
			continue;
		}
		free(a);
		cur_in = xmalloc(sizeof *cur_in);
		memset(cur_in, 0, sizeof *cur_in);
		cur_in->fd = fd;
		return 1;
	}
}

static int main_record(char **r, size_t *len)
{
	for (;;) {
		if (!cur_in && !open_next())
			return 0;
		if (read_record(cur_in, r, len)) {
			set_num(V_NR, num(&globals[V_NR]->v) + 1);
			set_num(V_FNR, num(&globals[V_FNR]->v) + 1);
			return 1;
		}
		close_main();
	}
}

static val do_getline(struct node *n)
{
	char nb[512], *r;
	size_t len;
	struct input *in = NULL;
	struct ref ref;
	val v;
	if (!n->op) {
		if (!main_record(&r, &len))
			return mknum(0);
	} else {
		char *name;
		v = eval(n->b);
		name = xstrdup(str(&v, nb));
		vfree(&v);
		in = in_stream(name, n->op == '|');
		free(name);
		if (!in)
			return mknum(-1);
		if (!read_record(in, &r, &len))
			return mknum(0);
		if (n->op == '|')
			set_num(V_NR, num(&globals[V_NR]->v) + 1);
	}
	if (!n->a) {
		set_record(r, len);
		return mknum(1);
	}
	v = mkstrnum(r, len);
	resolve_ref(n->a, &ref);
	ref_set(&ref, v);
	free(ref.key);
	return mknum(1);
}

static void format(struct sbuf *out, const char *fmt, struct node *arg)
{
	const char *p, *q;
	char spec[64], nb[512];
	for (p = fmt; *p; p++) {
		size_t k = 0, need;
		int width = 0, prec = -1;
		char conv, *buf, *dot;
		val v;
		if (*p != '%') {
			sb_addc(out, *p);
			continue;
		}
		if (p[1] == '%') {
			sb_addc(out, '%');
			p++;
			continue;
		}
		q = p + 1;
		spec[k++] = '%';
		while (*q && strchr("-+ #0", *q)) {
			if (k < 10)
				spec[k++] = *q;
			q++;
		}
		if (*q == '*') {
			v = arg ? eval(arg) : UNINIT;
			arg = arg ? arg->next : NULL;
			width = (int)num(&v);
			vfree(&v);
			k += snprintf(spec + k, 16, "%d", width);
			q++;
		} else
			while (isdigit((unsigned char)*q)) {
				width = width * 10 + *q - '0';
				if (k < 24)
					spec[k++] = *q;
				q++;
			}
		if (*q == '.') {
			spec[k++] = '.';
			q++;
			if (*q == '*') {
				v = arg ? eval(arg) : UNINIT;
				arg = arg ? arg->next : NULL;
				prec = (int)num(&v);
				vfree(&v);
				k += snprintf(spec + k, 16, "%d", prec);
				q++;
			} else {
				prec = 0;
				while (isdigit((unsigned char)*q)) {
					prec = prec * 10 + *q - '0';
					if (k < 40)
						spec[k++] = *q;
					q++;
				}
			}
		}
		while (*q && strchr("hlLqjzt", *q))
			q++;
		if (!(conv = *q)) {
			sb_add(out, p, strlen(p));
			return;
		}
		if (!strchr("diouxXeEfFgGaAcs", conv)) {
			sb_add(out, p, q - p + 1);
			p = q;
			continue;
		}
		v = arg ? eval(arg) : UNINIT;
		arg = arg ? arg->next : NULL;
		if (prec < 0 && (dot = memchr(spec, '.', k)))
			k = (size_t)(dot - spec);
		need = (size_t)(width < 0 ? -(long)width : width) + (size_t)(prec > 0 ? prec : 0) + 400;
		if (conv == 's' || conv == 'c') {
			char one[2] = { 0, 0 };
			const char *s = one;
			if (conv == 'c') {
				int numeric = is_numeric(&v);
				one[0] = numeric ? (char)(int)num(&v) : *str(&v, nb);
				if (!one[0] && !numeric) {
					vfree(&v);
					p = q;
					continue;
				}
				if (!one[0]) {
					sb_addc(out, 0);
					vfree(&v);
					p = q;
					continue;
				}
				spec[k] = 0;
				if ((dot = strchr(spec, '.')))
					k = (size_t)(dot - spec);
			} else
				s = str(&v, nb);
			spec[k++] = 's';
			spec[k] = 0;
			need += strlen(s);
			buf = xmalloc(need);
			sb_add(out, buf, (size_t)snprintf(buf, need, spec, s));
		} else {
			double x = num(&v);
			buf = xmalloc(need);
			if (strchr("diouxX", conv) && (isnan(x) || isinf(x))) {
				const char *s = fmtnum(x, "%g", nb);
				snprintf(spec, sizeof spec, "%%%ds", width);
				sb_add(out, buf, (size_t)snprintf(buf, need, spec, s));
			} else if (conv == 'd' || conv == 'i') {
				spec[k++] = 'l';
				spec[k++] = 'l';
				spec[k++] = 'd';
				spec[k] = 0;
				sb_add(out, buf,
				       (size_t)snprintf(buf, need, spec, x >= 9.2e18 ? 9223372036854775807LL : x <= -9.2e18 ? (-9223372036854775807LL - 1) : (long long)x));
			} else if (strchr("ouxX", conv)) {
				spec[k++] = 'l';
				spec[k++] = 'l';
				spec[k++] = conv;
				spec[k] = 0;
				sb_add(out, buf, (size_t)snprintf(buf, need, spec, (unsigned long long)(long long)x));
			} else {
				spec[k++] = conv;
				spec[k] = 0;
				sb_add(out, buf, (size_t)snprintf(buf, need, spec, x));
			}
		}
		free(buf);
		vfree(&v);
		p = q;
	}
}

static double next_rand(void)
{
	rstate = rstate * 6364136223846793005ULL + 1442695040888963407ULL;
	return (double)(rstate >> 11) * (1.0 / 9007199254740992.0);
}

static void seed_rand(double s)
{
	seed = s;
	rstate = (unsigned long long)(long long)s * 2654435761ULL + 88172645463325252ULL;
	next_rand();
}

static val do_sub(struct node *n, int global)
{
	struct node *ra = n->a, *rp = ra ? ra->next : NULL, *tg = rp ? rp->next : NULL;
	char nb[512], *repl, *s;
	struct ref r;
	struct regex *re;
	struct sbuf out = { 0 };
	const char *p, *st, *en, *prev_end = NULL, *end;
	int count = 0;
	val v;
	if (!rp)
		fatal("sub/gsub: not enough arguments");
	v = eval(rp);
	repl = xstrdup(str(&v, nb));
	vfree(&v);
	if (tg && is_lvalue(tg))
		resolve_ref(tg, &r);
	else if (tg) {
		memset(&r, 0, sizeof r);
		r.kind = R_NONE;
	} else {
		memset(&r, 0, sizeof r);
		r.kind = R_FIELD;
	}
	v = tg && !is_lvalue(tg) ? eval(tg) : ref_get(&r);
	s = xstrdup(str(&v, nb));
	vfree(&v);
	re = node_re(ra);
	end = s + strlen(s);
	for (p = s; p <= end && rx_search(re, s, p, RX_LONGEST, &st, &en);) {
		const char *c;
		if (en == st && st == prev_end && count) {
			if (!*st)
				break;
			sb_addc(&out, *st);
			p = st + 1;
			continue;
		}
		sb_add(&out, p, st - p);
		for (c = repl; *c; c++)
			if (*c == '\\' && (c[1] == '&' || c[1] == '\\'))
				sb_addc(&out, *++c);
			else if (*c == '&')
				sb_add(&out, st, en - st);
			else
				sb_addc(&out, *c);
		count++;
		prev_end = en;
		if (en == st) {
			if (!*st) {
				p = st + 1;
				break;
			}
			sb_addc(&out, *st);
			p = st + 1;
		} else
			p = en;
		if (!global)
			break;
	}
	if (count) {
		if (p <= end)
			sb_add(&out, p, strlen(p));
		ref_set(&r, mkstr_own(sb_take(&out)));
	}
	free(out.s);
	free(r.key);
	free(repl);
	free(s);
	return mknum(count);
}

static val builtin(struct node *n)
{
	struct node *a = n->a;
	char nb[512], nb2[512];
	val v, w;
	double x;
	char *s;
	int na = 0;
	struct node *t;
	for (t = a; t; t = t->next)
		na++;
	switch (n->op) {
	case B_LENGTH:
		if (!a)
			return mknum((double)strlen(record()));
		if (a->type == N_VAR) {
			struct var *vr = var_of(a);
			if (vr->kind == K_ARRAY)
				return mknum((double)vr->arr->count);
			if (vr->kind == K_UNTYPED && vr->pend && resolve(vr->pend)->kind == K_ARRAY)
				return mknum((double)resolve(vr->pend)->arr->count);
		}
		v = eval(a);
		x = (double)strlen(str(&v, nb));
		vfree(&v);
		return mknum(x);
	case B_SUBSTR: {
		double m, len, end;
		size_t sl;
		if (na < 2)
			fatal("substr: not enough arguments");
		v = eval(a);
		s = xstrdup(str(&v, nb));
		vfree(&v);
		sl = strlen(s);
		w = eval(a->next);
		m = trunc(num(&w));
		vfree(&w);
		if (m < 1)
			m = 1;
		end = (double)sl + 1;
		if (na > 2) {
			w = eval(a->next->next);
			len = trunc(num(&w));
			vfree(&w);
			if (m + len < end)
				end = m + len;
		}
		if (m < 1)
			m = 1;
		if (isnan(m) || isnan(end) || end <= m) {
			free(s);
			return mkstr("");
		}
		s[(size_t)end - 1] = 0;
		v = mkstr(s + (size_t)m - 1);
		free(s);
		return v;
	}
	case B_INDEX: {
		const char *f;
		if (na < 2)
			fatal("index: not enough arguments");
		v = eval(a);
		w = eval(a->next);
		s = xstrdup(str(&v, nb));
		f = *str(&w, nb2) ? strstr(s, str(&w, nb2)) : NULL;
		x = f ? (double)(f - s + 1) : 0;
		free(s);
		vfree(&v);
		vfree(&w);
		return mknum(x);
	}
	case B_SPLIT: {
		struct strlist l = { 0 };
		struct arr *ar;
		char key[32], *fs = NULL;
		struct regex *re = NULL;
		int i;
		if (na < 2 || a->next->type != N_VAR)
			fatal("split: second argument must be an array");
		v = eval(a);
		s = xstrdup(str(&v, nb));
		vfree(&v);
		if (na > 2 && a->next->next->type == N_REGEX)
			re = a->next->next->re;
		else if (na > 2) {
			w = eval(a->next->next);
			fs = xstrdup(str(&w, nb));
			vfree(&w);
		} else
			fs = xstrdup(gstr(V_FS, nb));
		split_str(s, fs ? fs : "", re, 0, &l);
		ar = get_arr(var_of(a->next));
		aclear(ar);
		for (i = 0; i < l.n; i++) {
			struct elem *e;
			snprintf(key, sizeof key, "%d", i + 1);
			e = alookup(ar, key, 1);
			e->v = mkstrnum(l.v[i], strlen(l.v[i]));
			free(l.v[i]);
		}
		free(l.v);
		free(fs);
		free(s);
		return mknum(l.n);
	}
	case B_SUB:
	case B_GSUB:
		return do_sub(n, n->op == B_GSUB);
	case B_MATCH: {
		const char *st, *en;
		struct regex *re;
		if (na < 2)
			fatal("match: not enough arguments");
		v = eval(a);
		s = xstrdup(str(&v, nb));
		vfree(&v);
		re = node_re(a->next);
		if (rx_search(re, s, s, RX_LONGEST, &st, &en)) {
			set_num(V_RSTART, (double)(st - s + 1));
			set_num(V_RLENGTH, (double)(en - st));
		} else {
			set_num(V_RSTART, 0);
			set_num(V_RLENGTH, -1);
		}
		free(s);
		return vcopy(&globals[V_RSTART]->v);
	}
	case B_SPRINTF: {
		struct sbuf b = { 0 };
		if (!a)
			fatal("sprintf: no format");
		v = eval(a);
		s = xstrdup(str(&v, nb));
		vfree(&v);
		format(&b, s, a->next);
		free(s);
		return mkstr_own(sb_take(&b));
	}
	case B_SIN: case B_COS: case B_EXP: case B_LOG: case B_SQRT: case B_INT:
		v = a ? eval(a) : UNINIT;
		x = num(&v);
		vfree(&v);
		switch (n->op) {
		case B_SIN: return mknum(sin(x));
		case B_COS: return mknum(cos(x));
		case B_EXP: return mknum(exp(x));
		case B_LOG: return mknum(log(x));
		case B_SQRT: return mknum(sqrt(x));
		}
		return mknum(x < 0 ? ceil(x) : floor(x));
	case B_ATAN2:
		if (na < 2)
			fatal("atan2: not enough arguments");
		v = eval(a);
		w = eval(a->next);
		x = atan2(num(&v), num(&w));
		vfree(&v);
		vfree(&w);
		return mknum(x);
	case B_RAND:
		return mknum(next_rand());
	case B_SRAND: {
		double prev = seed;
		if (a) {
			v = eval(a);
			seed_rand(num(&v));
			vfree(&v);
		} else
			seed_rand((double)time(NULL));
		return mknum(prev);
	}
	case B_TOLOWER:
	case B_TOUPPER: {
		char *c;
		v = a ? eval(a) : UNINIT;
		s = xstrdup(str(&v, nb));
		vfree(&v);
		for (c = s; *c; c++)
			*c = (char)(n->op == B_TOLOWER ? tolower((unsigned char)*c) : toupper((unsigned char)*c));
		return mkstr_own(s);
	}
	case B_SYSTEM: {
		int st;
		v = a ? eval(a) : UNINIT;
		flush_all();
		st = system(str(&v, nb));
		vfree(&v);
		return mknum(st < 0 ? -1 : WIFEXITED(st) ? WEXITSTATUS(st) : 256 + WTERMSIG(st));
	}
	case B_CLOSE:
		v = a ? eval(a) : UNINIT;
		x = close_named(str(&v, nb));
		vfree(&v);
		return mknum(x);
	case B_FFLUSH:
		flush_all();
		return mknum(0);
	case B_SYSTIME:
		return mknum((double)time(NULL));
	case B_STRFTIME: {
		char out[1024];
		time_t tt = time(NULL);
		struct tm tm;
		s = xstrdup("%a %b %e %H:%M:%S %Z %Y");
		if (a) {
			free(s);
			v = eval(a);
			s = xstrdup(str(&v, nb));
			vfree(&v);
			if (a->next) {
				w = eval(a->next);
				tt = (time_t)num(&w);
				vfree(&w);
			}
		}
		if (na > 2) {
			w = eval(a->next->next);
			if (truth(&w))
				gmtime_r(&tt, &tm);
			else
				localtime_r(&tt, &tm);
			vfree(&w);
		} else
			localtime_r(&tt, &tm);
		out[strftime(out, sizeof out, s, &tm)] = 0;
		free(s);
		return mkstr(out);
	}
	}
	return UNINIT;
}

static val call(struct node *n)
{
	struct func *f = &funcs[n->op];
	struct node *a = n->a;
	struct var *locals, *saved;
	int i, na = 0, rc;
	val r;
	for (; a; a = a->next)
		na++;
	if (na > f->nparams)
		fatal("function %s called with %d args, accepts only %d", f->name, na, f->nparams);
	locals = xmalloc((f->nparams ? f->nparams : 1) * sizeof *locals);
	for (i = 0, a = n->a; i < f->nparams; i++, a = a ? a->next : NULL) {
		struct var *l = &locals[i];
		memset(l, 0, sizeof *l);
		l->v = UNINIT;
		if (!a)
			continue;
		if (a->type == N_VAR) {
			struct var *cv;
			if (!a->local && a->op == V_NF)
				ensure_fields();
			cv = var_of(a);
			if (cv->kind == K_ARRAY) {
				l->ref = cv;
				continue;
			}
			if (cv->kind == K_UNTYPED) {
				l->pend = cv;
				continue;
			}
		}
		l->v = eval(a);
		l->kind = K_SCALAR;
	}
	if (++depth > 20000)
		fatal("function call nesting too deep");
	saved = frame;
	frame = locals;
	rc = exec(f->body);
	frame = saved;
	depth--;
	for (i = 0; i < f->nparams; i++) {
		vfree(&locals[i].v);
		if (locals[i].kind == K_ARRAY && !locals[i].ref) {
			aclear(locals[i].arr);
			free(locals[i].arr);
		}
	}
	free(locals);
	if (rc != C_RETURN)
		return UNINIT;
	r = retval;
	retval = UNINIT;
	return r;
}

static val eval(struct node *n)
{
	char nb[512], nb2[512];
	val a, b;
	struct ref r;
	double x, y;
	int t;
	switch (n->type) {
	case N_NUM:
		return mknum(n->num);
	case N_STR:
		return mkstr(n->str);
	case N_REGEX:
		return mknum(rx_exec(n->re, record()));
	case N_VAR: {
		struct var *v;
		if (!n->local && n->op == V_NF)
			ensure_fields();
		v = var_of(n);
		if (v->kind == K_ARRAY)
			fatal("can't use array in scalar context");
		return vcopy(&v->v);
	}
	case N_FIELD:
		a = eval(n->a);
		x = num(&a);
		vfree(&a);
		return get_field(field_index(x));
	case N_INDEX: {
		char *key = subscript(n->b);
		struct elem *e = alookup(get_arr(var_of(n->a)), key, 1);
		free(key);
		return vcopy(&e->v);
	}
	case N_ASSIGN:
		if (n->op == '=') {
			b = eval(n->b);
			resolve_ref(n->a, &r);
			a = vcopy(&b);
			ref_set(&r, b);
			free(r.key);
			return a;
		}
		resolve_ref(n->a, &r);
		a = ref_get(&r);
		b = eval(n->b);
		x = arith(n->op, num(&a), num(&b));
		vfree(&a);
		vfree(&b);
		ref_set(&r, mknum(x));
		free(r.key);
		return mknum(x);
	case N_COND:
		a = eval(n->a);
		t = truth(&a);
		vfree(&a);
		return eval(t ? n->b : n->c);
	case N_AND:
	case N_OR:
		a = eval(n->a);
		t = truth(&a);
		vfree(&a);
		if (t == (n->type == N_OR))
			return mknum(t);
		b = eval(n->b);
		t = truth(&b);
		vfree(&b);
		return mknum(t);
	case N_NOT:
		a = eval(n->a);
		t = !truth(&a);
		vfree(&a);
		return mknum(t);
	case N_IN: {
		char *key = subscript(n->a);
		t = alookup(get_arr(var_of(n->b)), key, 0) != NULL;
		free(key);
		return mknum(t);
	}
	case N_MATCH: {
		char *s;
		a = eval(n->a);
		s = xstrdup(str(&a, nb));
		vfree(&a);
		t = rx_exec(node_re(n->b), s);
		free(s);
		return mknum(n->op == '~' ? t : !t);
	}
	case N_CMP:
		a = eval(n->a);
		b = eval(n->b);
		t = compare(&a, &b);
		vfree(&a);
		vfree(&b);
		switch (n->op) {
		case '<': return mknum(t < 0);
		case T_LE: return mknum(t <= 0);
		case T_NE: return mknum(t != 0);
		case T_EQ: return mknum(t == 0);
		case T_GE: return mknum(t >= 0);
		}
		return mknum(t > 0);
	case N_CONCAT: {
		struct sbuf sb = { 0 };
		const char *s1, *s2;
		a = eval(n->a);
		b = eval(n->b);
		s1 = str(&a, nb);
		s2 = str(&b, nb2);
		sb_add(&sb, s1, strlen(s1));
		sb_add(&sb, s2, strlen(s2));
		vfree(&a);
		vfree(&b);
		return mkstr_own(sb_take(&sb));
	}
	case N_BINARY:
		a = eval(n->a);
		b = eval(n->b);
		x = num(&a);
		y = num(&b);
		vfree(&a);
		vfree(&b);
		return mknum(arith(n->op, x, y));
	case N_UMINUS:
	case N_UPLUS:
		a = eval(n->a);
		x = num(&a);
		vfree(&a);
		return mknum(n->type == N_UMINUS ? -x : x);
	case N_PREINC:
	case N_PREDEC:
	case N_POSTINC:
	case N_POSTDEC:
		resolve_ref(n->a, &r);
		a = ref_get(&r);
		x = num(&a);
		vfree(&a);
		y = x + (n->type == N_PREINC || n->type == N_POSTINC ? 1 : -1);
		ref_set(&r, mknum(y));
		free(r.key);
		return mknum(n->type == N_PREINC || n->type == N_PREDEC ? y : x);
	case N_CALL:
		return call(n);
	case N_BUILTIN:
		return builtin(n);
	case N_GETLINE:
		return do_getline(n);
	}
	fatal("a parenthesized list is only valid with 'in' or print");
	return UNINIT;
}

static FILE *target(struct node *s)
{
	char nb[512];
	val v;
	FILE *f;
	if (!s->op)
		return stdout;
	v = eval(s->b);
	f = out_stream(s->op, str(&v, nb));
	vfree(&v);
	return f;
}

static int exec(struct node *s)
{
	char nb[512];
	val v;
	int rc;
	if (!s)
		return C_NORMAL;
	switch (s->type) {
	case S_BLOCK:
		for (s = s->a; s; s = s->next)
			if ((rc = exec(s)))
				return rc;
		return C_NORMAL;
	case S_EXPR:
		v = eval(s->a);
		vfree(&v);
		return C_NORMAL;
	case S_PRINT: {
		struct sbuf b = { 0 };
		struct node *a;
		const char *t;
		if (!s->a) {
			t = record();
			sb_add(&b, t, reclen);
		}
		for (a = s->a; a; a = a->next) {
			v = eval(a);
			t = outstr(&v, nb);
			sb_add(&b, t, strlen(t));
			vfree(&v);
			if (a->next) {
				t = gstr(V_OFS, nb);
				sb_add(&b, t, strlen(t));
			}
		}
		t = gstr(V_ORS, nb);
		sb_add(&b, t, strlen(t));
		fwrite(b.s, 1, b.len, target(s));
		free(b.s);
		return C_NORMAL;
	}
	case S_PRINTF: {
		struct sbuf b = { 0 };
		char *fmt;
		v = eval(s->a);
		fmt = xstrdup(str(&v, nb));
		vfree(&v);
		format(&b, fmt, s->a->next);
		fwrite(b.s ? b.s : "", 1, b.len, target(s));
		free(b.s);
		free(fmt);
		return C_NORMAL;
	}
	case S_IF:
		v = eval(s->a);
		rc = truth(&v);
		vfree(&v);
		return exec(rc ? s->b : s->c);
	case S_WHILE:
		for (;;) {
			v = eval(s->a);
			rc = truth(&v);
			vfree(&v);
			if (!rc)
				return C_NORMAL;
			rc = exec(s->b);
			if (rc == C_BREAK)
				return C_NORMAL;
			if (rc == C_RETURN)
				return rc;
		}
	case S_DO:
		for (;;) {
			rc = exec(s->a);
			if (rc == C_BREAK)
				return C_NORMAL;
			if (rc == C_RETURN)
				return rc;
			v = eval(s->b);
			rc = truth(&v);
			vfree(&v);
			if (!rc)
				return C_NORMAL;
		}
	case S_FOR:
		if ((rc = exec(s->a)))
			return rc;
		for (;;) {
			if (s->b) {
				v = eval(s->b);
				rc = truth(&v);
				vfree(&v);
				if (!rc)
					return C_NORMAL;
			}
			rc = exec(s->d);
			if (rc == C_BREAK)
				return C_NORMAL;
			if (rc == C_RETURN)
				return rc;
			exec(s->c);
		}
	case S_FORIN: {
		struct arr *ar = get_arr(var_of(s->b));
		struct elem *e;
		char **keys = xmalloc((ar->count ? ar->count : 1) * sizeof *keys);
		size_t i, k = 0;
		for (e = ar->first; e; e = e->next)
			keys[k++] = xstrdup(e->key);
		rc = C_NORMAL;
		for (i = 0; i < k; i++) {
			struct ref r;
			if (rc != C_BREAK && rc != C_RETURN && alookup(ar, keys[i], 0)) {
				resolve_ref(s->a, &r);
				ref_set(&r, mkstr(keys[i]));
				rc = exec(s->d);
			}
			free(keys[i]);
		}
		free(keys);
		return rc == C_RETURN ? rc : C_NORMAL;
	}
	case S_BREAK:
		return C_BREAK;
	case S_CONTINUE:
		return C_CONTINUE;
	case S_NEXT:
	case S_NEXTFILE:
		if (phase != I_MAIN)
			fatal("next used in BEGIN or END");
		if (s->type == S_NEXTFILE)
			close_main();
		longjmp(jb, J_NEXT);
	case S_EXIT:
		if (s->a) {
			v = eval(s->a);
			exit_code = (int)num(&v);
			vfree(&v);
		}
		longjmp(jb, J_EXIT);
	case S_RETURN:
		vfree(&retval);
		retval = s->a ? eval(s->a) : UNINIT;
		return C_RETURN;
	case S_DELETE: {
		struct arr *ar = get_arr(var_of(s->a));
		if (s->b) {
			char *key = subscript(s->b);
			adelete(ar, key);
			free(key);
		} else
			aclear(ar);
		return C_NORMAL;
	}
	}
	return C_NORMAL;
}

static int item_matches(struct item *it)
{
	val v;
	int t;
	if (!it->pat)
		return 1;
	v = eval(it->pat);
	t = truth(&v);
	vfree(&v);
	if (!it->pat2)
		return t;
	if (!it->in_range) {
		if (!t)
			return 0;
		it->in_range = 1;
	}
	v = eval(it->pat2);
	if (truth(&v))
		it->in_range = 0;
	vfree(&v);
	return 1;
}

static void run_action(struct item *it)
{
	if (it->action) {
		exec(it->action);
		return;
	}
	{
		char nb[512];
		const char *t = record();
		fwrite(t, 1, reclen, stdout);
		t = gstr(V_ORS, nb);
		fwrite(t, 1, strlen(t), stdout);
	}
}

static int run_phase(int kind)
{
	static struct item *it;
	phase = kind;
	if (setjmp(jb) == J_EXIT) {
		frame = NULL;
		depth = 0;
		return 1;
	}
	for (it = items; it; it = it->next)
		if (it->kind == kind)
			run_action(it);
	return 0;
}

static int main_loop(void)
{
	static struct item *it;
	char *r;
	size_t len;
	int j;
	phase = I_MAIN;
	for (;;) {
		j = setjmp(jb);
		frame = NULL;
		depth = 0;
		if (j == J_EXIT)
			return 1;
		if (!main_record(&r, &len))
			return 0;
		set_record(r, len);
		for (it = items; it; it = it->next)
			if (it->kind == I_MAIN && item_matches(it))
				run_action(it);
	}
}

static char *read_file(const char *path)
{
	struct sbuf b = { 0 };
	char buf[8192];
	ssize_t n;
	int fd = strcmp(path, "-") ? open(path, O_RDONLY | O_CLOEXEC) : 0;
	if (fd < 0)
		fatal("can't open source file %s: %s", path, strerror(errno));
	while ((n = read(fd, buf, sizeof buf)) > 0)
		sb_add(&b, buf, (size_t)n);
	if (fd)
		close(fd);
	return sb_take(&b);
}

static void usage(void)
{
	fprintf(stderr, "usage: awk [-F fs] [-v var=value] ['prog' | -f progfile] [file ...]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct sbuf prog = { 0 };
	char **assigns = NULL, *fs = NULL, key[32];
	int nassigns = 0, c, i, has_main = 0, has_end = 0, exited;
	struct arr *ar;
	struct item *it;
	struct stream *s;
	for (i = 0; i < V_SPECIALS; i++)
		global_index(special_names[i]);
	set_num(V_NR, 0);
	set_num(V_FNR, 0);
	set_num(V_NF, 0);
	set_str(V_FS, " ");
	set_str(V_OFS, " ");
	set_str(V_ORS, "\n");
	set_str(V_RS, "\n");
	set_str(V_FILENAME, "");
	set_str(V_SUBSEP, "\034");
	set_num(V_RSTART, 0);
	set_num(V_RLENGTH, -1);
	set_str(V_CONVFMT, "%.6g");
	set_str(V_OFMT, "%.6g");
	seed_rand(0);
	{
		struct rlimit rl;
		if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur < (256UL << 20)) {
			rl.rlim_cur = rl.rlim_max == RLIM_INFINITY || rl.rlim_max > (256UL << 20) ? 256UL << 20 : rl.rlim_max;
			setrlimit(RLIMIT_STACK, &rl);
		}
	}
	while ((c = getopt(argc, argv, "+F:v:f:")) != -1)
		switch (c) {
		case 'F':
			fs = optarg;
			break;
		case 'v':
			if (!is_assignment(optarg))
				usage();
			assigns = xrealloc(assigns, (nassigns + 1) * sizeof *assigns);
			assigns[nassigns++] = optarg;
			break;
		case 'f': {
			char *t = read_file(optarg);
			sb_add(&prog, t, strlen(t));
			sb_addc(&prog, '\n');
			free(t);
			break;
		}
		default:
			usage();
		}
	if (!prog.s) {
		if (optind >= argc)
			usage();
		sb_add(&prog, argv[optind], strlen(argv[optind]));
		optind++;
	}
	if (fs) {
		char *u = strcmp(fs, "t") ? unescape(fs, strlen(fs), 0) : xstrdup("\t");
		set_str(V_FS, u);
		free(u);
	}
	ar = get_arr(globals[V_ENVIRON]);
	for (i = 0; environ[i]; i++) {
		char *eq = strchr(environ[i], '=');
		if (eq) {
			char *k = xmalloc(eq - environ[i] + 1);
			memcpy(k, environ[i], eq - environ[i]);
			k[eq - environ[i]] = 0;
			alookup(ar, k, 1)->v = mkstrnum(eq + 1, strlen(eq + 1));
			free(k);
		}
	}
	ar = get_arr(globals[V_ARGV]);
	alookup(ar, "0", 1)->v = mkstr("awk");
	for (i = optind; i < argc; i++) {
		snprintf(key, sizeof key, "%d", i - optind + 1);
		alookup(ar, key, 1)->v = mkstrnum(argv[i], strlen(argv[i]));
	}
	set_num(V_ARGC, argc - optind + 1);
	for (i = 0; i < nassigns; i++)
		assign_operand(assigns[i]);
	stdin_in.fd = 0;
	lex(prog.s);
	parse_program();
	for (it = items; it; it = it->next) {
		has_main |= it->kind == I_MAIN;
		has_end |= it->kind == I_END;
	}
	exited = run_phase(I_BEGIN);
	if (!exited && (has_main || has_end))
		exited = main_loop();
	if (has_end && !(exited && phase == I_END))
		run_phase(I_END);
	flush_all();
	while ((s = streams)) {
		streams = s->next;
		close_stream(s);
	}
	return exit_code;
}
