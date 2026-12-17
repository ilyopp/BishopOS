#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsh.h"

enum {
	T_EOF, T_NEWLINE, T_WORD, T_SEMI, T_DSEMI, T_AMP, T_AND, T_OR, T_PIPE,
	T_LPAREN, T_RPAREN, T_REDIR, T_ARITH
};

struct src {
	const char *s;
	size_t pos;
	size_t len;
	char *alias;
	char *owned;
	struct src *prev;
};

struct tok {
	int type;
	char *text;
	int fd;
	int rtype;
	int checked;
};

struct pvec {
	void **v;
	int n;
	int cap;
};

struct parser {
	struct src base;
	struct src *in;
	const char *name;
	int quiet;
	int line;
	struct arena *arena;
	struct tok tok;
	int have;
	struct redir *here[32];
	int nhere;
	int depth;
	int extglob;
	int match;
	int mline;
	const char *cword;
	int cline;
	jmp_buf jb;
};

static const char *const reserved[] = {
	"if", "then", "elif", "else", "fi", "do", "done", "case", "esac",
	"while", "until", "for", "in", "{", "}", "!", "function", "[[", "]]", "time", "select", "coproc",
	NULL,
};

const char *reserved_name(int i)
{
	return reserved[i];
}

int is_reserved(const char *s)
{
	int i;
	for (i = 0; reserved[i]; i++)
		if (!strcmp(reserved[i], s))
			return 1;
	return 0;
}

struct parser *parser_new(const char *text, const char *name, int quiet, int line)
{
	struct parser *p = xmalloc(sizeof *p);
	memset(p, 0, sizeof *p);
	p->base.s = text;
	p->base.len = strlen(text);
	p->in = &p->base;
	p->name = name;
	p->quiet = quiet;
	p->line = line;
	return p;
}

void parser_free(struct parser *p)
{
	struct src *s;
	while (p->in != &p->base) {
		s = p->in;
		p->in = s->prev;
		free(s->owned);
		free(s->alias);
		free(s);
	}
	free(p);
}

const char *parser_at(struct parser *p)
{
	return p->base.s + p->base.pos;
}

static void incomplete(struct parser *p)
{
	longjmp(p->jb, P_INCOMPLETE);
}

static void unmatched(struct parser *p, int ch, int line)
{
	p->match = ch;
	p->mline = line;
	longjmp(p->jb, P_INCOMPLETE);
}

static void report(struct parser *p, const char *fmt, const char *arg)
{
	char msg[256];
	if (p->quiet == 2)
		return;
	snprintf(msg, sizeof msg, fmt, arg);
	if (p->name)
		dprintf(2, "%s: line %d: %s\n", p->name, p->line, msg);
	else if (!interactive)
		dprintf(2, "%s: %sline %d: %s\n", shell_name, dash_c ? "-c: " : "", p->line, msg);
	else
		dprintf(2, "bsh: %s\n", msg);
}

static void offending(struct parser *p)
{
	const char *s = p->base.s;
	size_t end = p->base.pos, start, e;
	if (p->quiet == 2 || interactive)
		return;
	if (end && s[end - 1] == '\n')
		end--;
	for (start = end; start && s[start - 1] != '\n'; start--)
		;
	for (e = end; s[e] && s[e] != '\n'; e++)
		;
	if (p->name)
		dprintf(2, "%s: line %d: `%.*s'\n", p->name, p->line, (int)(e - start), s + start);
	else
		dprintf(2, "%s: %sline %d: `%.*s'\n", shell_name, dash_c ? "-c: " : "", p->line, (int)(e - start), s + start);
}

static void syntax(struct parser *p)
{
	static const char *const names[] = {
		"end of file", "newline", "", ";", ";;", "&", "&&", "||", "|", "(", ")", "", "((",
	};
	const char *t = p->tok.type == T_WORD ? p->tok.text :
		p->tok.type == T_REDIR ? "redirection" : names[p->tok.type];
	report(p, "syntax error near unexpected token `%s'", t);
	offending(p);
	longjmp(p->jb, P_ERROR);
}

static int peekc(struct parser *p)
{
	struct src *s;
	while (p->in->pos >= p->in->len) {
		if (p->in == &p->base)
			return -1;
		s = p->in;
		p->in = s->prev;
		free(s->owned);
		free(s->alias);
		free(s);
	}
	return (unsigned char)p->in->s[p->in->pos];
}

static int peekc_at(struct parser *p, size_t off)
{
	if (p->in->pos + off < p->in->len)
		return (unsigned char)p->in->s[p->in->pos + off];
	return -1;
}

static void advance(struct parser *p)
{
	if (p->in == &p->base && p->in->s[p->in->pos] == '\n')
		p->line++;
	p->in->pos++;
}

static void put_adv(struct parser *p, struct sbuf *b)
{
	sb_putc(b, peekc(p));
	advance(p);
}

static int continuation(struct parser *p)
{
	if (peekc(p) == '\\' && peekc_at(p, 1) == '\n') {
		advance(p);
		advance(p);
		return 1;
	}
	return 0;
}

static void scan_dollar(struct parser *p, struct sbuf *b);
static void scan_dq(struct parser *p, struct sbuf *b);

static void scan_backquote(struct parser *p, struct sbuf *b)
{
	int c, line = p->line;
	put_adv(p, b);
	for (;;) {
		c = peekc(p);
		if (c < 0)
			unmatched(p, '`', line);
		put_adv(p, b);
		if (c == '`')
			return;
		if (c == '\\') {
			if (peekc(p) < 0)
				unmatched(p, '`', line);
			put_adv(p, b);
		}
	}
}

static void scan_squote(struct parser *p, struct sbuf *b)
{
	int c, line = p->line;
	put_adv(p, b);
	for (;;) {
		c = peekc(p);
		if (c < 0)
			unmatched(p, '\'', line);
		put_adv(p, b);
		if (c == '\'')
			return;
	}
}

static void scan_nested(struct parser *p, struct sbuf *b, int open, int close)
{
	int depth = 1, c, line = p->line;
	put_adv(p, b);
	for (;;) {
		c = peekc(p);
		if (c < 0)
			unmatched(p, close, close == '}' ? line : p->line);
		if (c == '\\') {
			put_adv(p, b);
			if (peekc(p) < 0)
				unmatched(p, close, close == '}' ? line : p->line);
			put_adv(p, b);
		} else if (c == '\'') {
			scan_squote(p, b);
		} else if (c == '"') {
			scan_dq(p, b);
		} else if (c == '`') {
			scan_backquote(p, b);
		} else if (c == '$') {
			put_adv(p, b);
			scan_dollar(p, b);
		} else {
			put_adv(p, b);
			if (c == open)
				depth++;
			else if (c == close && --depth == 0)
				return;
		}
	}
}

static struct node *parse_list(struct parser *p);
static struct tok *peek(struct parser *p, int cmdpos);
static void consume(struct parser *p);
static void skip_newlines(struct parser *p);
static void syntax(struct parser *p);

static void scan_cmdsub(struct parser *p, struct sbuf *b)
{
	struct tok saved = p->tok;
	const char *cw = p->cword;
	int have = p->have, nhere = p->nhere, cl = p->cline;
	size_t start;
	struct tok *t;

	if (p->in != &p->base || p->depth > 200) {
		scan_nested(p, b, '(', ')');
		return;
	}
	advance(p);
	start = p->base.pos;
	p->have = 0;
	p->nhere = 0;
	p->depth++;
	skip_newlines(p);
	if (peek(p, 1)->type != T_RPAREN)
		parse_list(p);
	t = peek(p, 0);
	if (t->type == T_EOF)
		unmatched(p, ')', p->line);
	if (t->type != T_RPAREN || p->in != &p->base)
		syntax(p);
	p->depth--;
	sb_puts(b, "(\002");
	sb_put(b, p->base.s + start, p->base.pos - 1 - start);
	sb_puts(b, "\003)");
	p->tok = saved;
	p->have = have;
	p->nhere = nhere;
	p->cword = cw;
	p->cline = cl;
}

static void scan_dollar(struct parser *p, struct sbuf *b)
{
	int c = peekc(p);
	if (c == '(' && peekc_at(p, 1) != '(')
		scan_cmdsub(p, b);
	else if (c == '(')
		scan_nested(p, b, '(', ')');
	else if (c == '{')
		scan_nested(p, b, '{', '}');
}

static void scan_dq(struct parser *p, struct sbuf *b)
{
	int c, line = p->line;
	put_adv(p, b);
	for (;;) {
		c = peekc(p);
		if (c < 0)
			unmatched(p, '"', line);
		if (c == '"') {
			put_adv(p, b);
			return;
		}
		if (c == '\\') {
			if (peekc_at(p, 1) == '\n') {
				advance(p);
				advance(p);
				continue;
			}
			put_adv(p, b);
			if (peekc(p) < 0)
				unmatched(p, '"', line);
			put_adv(p, b);
		} else if (c == '`') {
			scan_backquote(p, b);
		} else if (c == '$') {
			put_adv(p, b);
			scan_dollar(p, b);
		} else {
			put_adv(p, b);
		}
	}
}

static int is_meta(int c)
{
	return c < 0 || strchr(" \t\n;&|()<>", c) != NULL;
}

static int buf_is_name(struct sbuf *b, size_t len)
{
	size_t i;
	if (!len || !((b->s[0] >= 'a' && b->s[0] <= 'z') || (b->s[0] >= 'A' && b->s[0] <= 'Z') || b->s[0] == '_'))
		return 0;
	for (i = 1; i < len; i++) {
		char c = b->s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
			return 0;
	}
	return 1;
}

static int assign_target(struct sbuf *b)
{
	size_t len = b->len, i;
	int depth = 0;
	if (!len || b->s[len - 1] != '=')
		return 0;
	len--;
	if (len && b->s[len - 1] == '+')
		len--;
	if (len && b->s[len - 1] == ']') {
		for (i = 0; i < len; i++)
			if (b->s[i] == '[')
				break;
		if (i == len)
			return 0;
		for (size_t j = i; j < len; j++) {
			if (b->s[j] == '[')
				depth++;
			else if (b->s[j] == ']' && --depth == 0 && j != len - 1)
				return 0;
		}
		len = i;
	}
	return buf_is_name(b, len);
}

static int subscript_ahead(struct parser *p)
{
	size_t k = 1;
	int depth = 0, c;
	for (;; k++) {
		c = peekc_at(p, k);
		if (c < 0 || c == '\n')
			return 0;
		if (c == '\\') {
			k++;
			continue;
		}
		if (c == '[')
			depth++;
		else if (c == ']' && depth-- == 0)
			break;
	}
	c = peekc_at(p, k + 1);
	if (c == '=' || (c == '+' && peekc_at(p, k + 2) == '='))
		return (int)k;
	return 0;
}

static void scan_compound(struct parser *p, struct sbuf *b)
{
	int c, line = p->line, start = 1;
	put_adv(p, b);
	for (;;) {
		if (continuation(p))
			continue;
		c = peekc(p);
		if (c < 0)
			unmatched(p, '(', line);
		if (c == ')') {
			put_adv(p, b);
			return;
		}
		if (c == '#' && start) {
			while ((c = peekc(p)) >= 0 && c != '\n')
				advance(p);
			continue;
		}
		start = c == ' ' || c == '\t' || c == '\n';
		if (c == '\n') {
			advance(p);
			sb_putc(b, ' ');
		} else if (c == '\\') {
			put_adv(p, b);
			if (peekc(p) >= 0)
				put_adv(p, b);
		} else if (c == '\'') {
			scan_squote(p, b);
		} else if (c == '"') {
			scan_dq(p, b);
		} else if (c == '`') {
			scan_backquote(p, b);
		} else if (c == '$') {
			put_adv(p, b);
			scan_dollar(p, b);
		} else {
			put_adv(p, b);
		}
	}
}

static char *scan_word(struct parser *p)
{
	struct sbuf b = { 0 };
	char *w;
	int c, k;
	for (;;) {
		if (continuation(p))
			continue;
		c = peekc(p);
		if (c == '[' && buf_is_name(&b, b.len) && (k = subscript_ahead(p))) {
			while (k-- >= 0)
				put_adv(p, &b);
			continue;
		}
		if (c == '(' && assign_target(&b)) {
			scan_compound(p, &b);
			continue;
		}
		if ((c == '<' || c == '>') && peekc_at(p, 1) == '(' && peekc_at(p, 2) != '(') {
			put_adv(p, &b);
			scan_cmdsub(p, &b);
			continue;
		}
		if (c > 0 && strchr("?*+@!", c) && peekc_at(p, 1) == '(' && (p->extglob || shopts[SO_EXTGLOB])) {
			put_adv(p, &b);
			scan_nested(p, &b, '(', ')');
			continue;
		}
		if (is_meta(c))
			break;
		if (c == '\\') {
			if (peekc_at(p, 1) < 0) {
				if (p->in == &p->base)
					incomplete(p);
				advance(p);
				continue;
			}
			put_adv(p, &b);
			put_adv(p, &b);
		} else if (c == '\'') {
			scan_squote(p, &b);
		} else if (c == '"') {
			scan_dq(p, &b);
		} else if (c == '`') {
			scan_backquote(p, &b);
		} else if (c == '$') {
			put_adv(p, &b);
			scan_dollar(p, &b);
		} else {
			put_adv(p, &b);
		}
	}
	w = arena_strndup(p->arena, b.s ? b.s : "", b.len);
	free(b.s);
	return w;
}

static int heredoc_eof(struct parser *p, struct redir *r, int start)
{
	int line = p->line;
	if (p->quiet == 2)
		incomplete(p);
	if (p->base.pos && p->base.s[p->base.pos - 1] == '\n')
		line--;
	if (p->quiet == 0) {
		if (p->name)
			dprintf(2, "%s: line %d: ", p->name, line);
		else
			dprintf(2, "%s: line %d: ", shell_name, line);
		dprintf(2, "warning: here-document at line %d delimited by end-of-file (wanted `%s')\n", start, r->word);
	}
	return 1;
}

static void read_heredocs(struct parser *p)
{
	struct sbuf body = { 0 }, line = { 0 };
	struct redir *r;
	const char *l;
	int i, c, start = p->line;

	if (p->base.pos && p->base.s[p->base.pos - 1] == '\n')
		start--;
	for (i = 0; i < p->nhere; i++) {
		r = p->here[i];
		for (;;) {
			line.len = 0;
			if (line.s)
				line.s[0] = 0;
			for (;;) {
				c = peekc(p);
				if (c < 0)
					break;
				advance(p);
				if (c == '\n')
					break;
				sb_putc(&line, c);
			}
			if (c < 0 && !line.len && heredoc_eof(p, r, start))
				break;
			l = line.s ? line.s : "";
			if (r->strip)
				while (*l == '\t')
					l++;
			if (!strcmp(l, r->word))
				break;
			sb_puts(&body, l);
			sb_putc(&body, '\n');
			if (c < 0 && heredoc_eof(p, r, start))
				break;
		}
		r->body = arena_strndup(p->arena, body.s ? body.s : "", body.len);
		body.len = 0;
	}
	p->nhere = 0;
	free(body.s);
	free(line.s);
}

static void lex_redir(struct parser *p, struct tok *t, int fd)
{
	int c = peekc(p);
	advance(p);
	t->type = T_REDIR;
	if (c == '<') {
		t->fd = fd < 0 ? 0 : fd;
		if (peekc(p) == '<') {
			advance(p);
			if (peekc(p) == '<') {
				advance(p);
				t->rtype = R_HERESTR;
			} else if (peekc(p) == '-') {
				advance(p);
				t->rtype = R_HEREDOC;
				t->fd = fd < 0 ? 0 : fd;
				t->checked = 2;
			} else {
				t->rtype = R_HEREDOC;
			}
		} else if (peekc(p) == '&') {
			advance(p);
			t->rtype = R_DUPIN;
		} else if (peekc(p) == '>') {
			advance(p);
			t->rtype = R_RDWR;
		} else {
			t->rtype = R_IN;
		}
	} else {
		t->fd = fd < 0 ? 1 : fd;
		if (peekc(p) == '>') {
			advance(p);
			t->rtype = R_APPEND;
		} else if (peekc(p) == '&') {
			advance(p);
			t->rtype = R_DUPOUT;
		} else {
			t->rtype = R_OUT;
			if (peekc(p) == '|') {
				advance(p);
				t->rtype = R_CLOBBER;
			}
		}
	}
}

static void lex(struct parser *p)
{
	struct tok *t = &p->tok;
	struct sbuf b = { 0 };
	size_t i;
	int c, fd;

	t->text = NULL;
	t->checked = 0;
	for (;;) {
		c = peekc(p);
		if (c == ' ' || c == '\t')
			advance(p);
		else if (!continuation(p))
			break;
	}
	if (c == '#') {
		while ((c = peekc(p)) >= 0 && c != '\n')
			advance(p);
	}
	if (c < 0) {
		if (p->nhere)
			read_heredocs(p);
		t->type = T_EOF;
		return;
	}
	if (c == '\n') {
		advance(p);
		t->type = T_NEWLINE;
		if (p->nhere)
			read_heredocs(p);
		return;
	}
	if (c == ';') {
		advance(p);
		t->type = T_SEMI;
		t->fd = 0;
		if (peekc(p) == ';') {
			advance(p);
			t->type = T_DSEMI;
			if (peekc(p) == '&') {
				advance(p);
				t->fd = 2;
			}
		} else if (peekc(p) == '&') {
			advance(p);
			t->type = T_DSEMI;
			t->fd = 1;
		}
		return;
	}
	if (c == '&') {
		advance(p);
		if (peekc(p) == '&') {
			advance(p);
			t->type = T_AND;
		} else if (peekc(p) == '>') {
			advance(p);
			t->type = T_REDIR;
			t->fd = 1;
			t->rtype = R_BOTH;
			if (peekc(p) == '>') {
				advance(p);
				t->rtype = R_BOTHAPP;
			}
		} else {
			t->type = T_AMP;
		}
		return;
	}
	if (c == '|') {
		advance(p);
		t->type = T_PIPE;
		t->fd = 0;
		if (peekc(p) == '|') {
			advance(p);
			t->type = T_OR;
		} else if (peekc(p) == '&') {
			advance(p);
			t->fd = 1;
		}
		return;
	}
	if (c == '(') {
		if (peekc_at(p, 1) == '(') {
			advance(p);
			scan_nested(p, &b, '(', ')');
			if (peekc(p) == ')' && b.len >= 2 && b.s[b.len - 1] == ')') {
				advance(p);
				t->type = T_ARITH;
				t->text = arena_strndup(p->arena, b.s + 1, b.len - 2);
				free(b.s);
				return;
			}
			free(b.s);
			report(p, "syntax error near `%s'", "((");
			longjmp(p->jb, P_ERROR);
		}
		advance(p);
		t->type = T_LPAREN;
		return;
	}
	if (c == ')') {
		advance(p);
		t->type = T_RPAREN;
		return;
	}
	if ((c == '<' || c == '>') && !(peekc_at(p, 1) == '(' && peekc_at(p, 2) != '(')) {
		lex_redir(p, t, -1);
		return;
	}
	if (c >= '0' && c <= '9') {
		for (i = 0, fd = 0; (c = peekc_at(p, i)) >= '0' && c <= '9' && i < 4; i++)
			fd = fd * 10 + c - '0';
		if (c == '<' || c == '>') {
			while (i--)
				advance(p);
			lex_redir(p, t, fd);
			return;
		}
	}
	t->type = T_WORD;
	t->text = scan_word(p);
	i = strlen(t->text);
	c = peekc(p);
	if (i > 2 && t->text[0] == '{' && t->text[i - 1] == '}' && (c == '<' || c == '>')) {
		char *var = arena_strndup(p->arena, t->text + 1, i - 2), *base, *sub;
		if (ref_split(var, &base, &sub) < 0)
			return;
		free(base);
		free(sub);
		lex_redir(p, t, -1);
		t->text = var;
	}
}

static int plain_word(const char *s)
{
	return !strpbrk(s, "'\"\\$`");
}

static struct tok *peek(struct parser *p, int cmdpos)
{
	struct src *s, *q;
	const char *val;
	for (;;) {
		if (!p->have) {
			lex(p);
			p->have = 1;
		}
		if (!cmdpos || p->tok.checked == 1 || p->tok.type != T_WORD)
			return &p->tok;
		p->tok.checked = 1;
		if (!plain_word(p->tok.text) || !(val = alias_get(p->tok.text)))
			return &p->tok;
		for (q = p->in; q; q = q->prev)
			if (q->alias && !strcmp(q->alias, p->tok.text))
				return &p->tok;
		s = xmalloc(sizeof *s);
		s->owned = xmalloc(strlen(val) + 2);
		strcpy(s->owned, val);
		strcat(s->owned, " ");
		s->s = s->owned;
		s->pos = 0;
		s->len = strlen(s->owned);
		s->alias = xstrdup(p->tok.text);
		s->prev = p->in;
		p->in = s;
		p->have = 0;
	}
}

static void consume(struct parser *p)
{
	p->have = 0;
}

static int at_word(struct parser *p, const char *w)
{
	struct tok *t = peek(p, 1);
	return t->type == T_WORD && !strcmp(t->text, w);
}

static void expect_word(struct parser *p, const char *w)
{
	if (at_word(p, w)) {
		consume(p);
		return;
	}
	if (p->tok.type == T_EOF)
		incomplete(p);
	syntax(p);
}

static void expect(struct parser *p, int type)
{
	struct tok *t = peek(p, 0);
	if (t->type == type) {
		consume(p);
		return;
	}
	if (t->type == T_EOF)
		incomplete(p);
	syntax(p);
}

static void skip_newlines(struct parser *p)
{
	while (peek(p, 0)->type == T_NEWLINE)
		consume(p);
}

static void vpush(struct pvec *v, void *x)
{
	if (v->n == v->cap) {
		v->cap = v->cap ? v->cap * 2 : 8;
		v->v = xrealloc(v->v, v->cap * sizeof *v->v);
	}
	v->v[v->n++] = x;
}

static void *vfinish(struct parser *p, struct pvec *v)
{
	void **a = NULL;
	if (v->n) {
		a = arena_alloc(p->arena, v->n * sizeof *a);
		memcpy(a, v->v, v->n * sizeof *a);
	}
	free(v->v);
	v->v = NULL;
	return a;
}

static struct node *mk(struct parser *p, int type)
{
	struct node *n = arena_alloc(p->arena, sizeof *n);
	n->type = type;
	n->line = p->line;
	return n;
}

static struct node *mk2(struct parser *p, int type, struct node *a, struct node *b)
{
	struct node *n = mk(p, type);
	n->a = a;
	n->b = b;
	return n;
}

static int is_terminator(struct parser *p)
{
	static const char *const words[] = { "then", "elif", "else", "fi", "do", "done", "esac", "}", NULL };
	struct tok *t = peek(p, 1);
	int i;
	if (t->type == T_EOF || t->type == T_RPAREN || t->type == T_DSEMI)
		return 1;
	if (t->type != T_WORD)
		return 0;
	for (i = 0; words[i]; i++)
		if (!strcmp(t->text, words[i]))
			return 1;
	return 0;
}

static struct node *parse_and_or(struct parser *p);
static struct node *parse_command(struct parser *p);

static struct node *parse_list(struct parser *p)
{
	struct node *list = NULL, *n;
	struct tok *t;
	skip_newlines(p);
	if (is_terminator(p)) {
		if (p->tok.type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	for (;;) {
		n = parse_and_or(p);
		t = peek(p, 0);
		if (t->type == T_AMP)
			n = mk2(p, N_BG, n, NULL);
		list = list ? mk2(p, N_SEQ, list, n) : n;
		if (t->type != T_SEMI && t->type != T_AMP && t->type != T_NEWLINE)
			break;
		consume(p);
		skip_newlines(p);
		if (is_terminator(p))
			break;
	}
	return list;
}

static void parse_redir(struct parser *p, struct pvec *v)
{
	struct redir *r = arena_alloc(p->arena, sizeof *r);
	struct tok *t = peek(p, 0);
	struct sbuf b = { 0 };
	const char *s;

	r->fd = t->fd;
	r->type = t->rtype;
	r->strip = t->checked == 2;
	r->var = t->text;
	consume(p);
	t = peek(p, 0);
	if (t->type != T_WORD) {
		if (t->type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	r->word = t->text;
	consume(p);
	if (r->type == R_HEREDOC) {
		for (s = r->word; *s; s++) {
			if (*s == '\'' || *s == '"') {
				r->quoted = 1;
			} else if (*s == '\\' && s[1]) {
				r->quoted = 1;
				sb_putc(&b, *++s);
			} else {
				sb_putc(&b, *s);
			}
		}
		r->word = arena_strndup(p->arena, b.s ? b.s : "", b.len);
		free(b.s);
		if (p->nhere == 32) {
			report(p, "%s", "too many here-documents");
			longjmp(p->jb, P_ERROR);
		}
		p->here[p->nhere++] = r;
	}
	vpush(v, r);
}

static void parse_redirs(struct parser *p, struct node *n)
{
	struct pvec v = { 0 };
	while (peek(p, 0)->type == T_REDIR)
		parse_redir(p, &v);
	n->nredirs = v.n;
	n->redirs = vfinish(p, &v);
}

static int is_assignment(const char *w)
{
	int n = name_len(w), depth = 0;
	if (n && w[n] == '[') {
		for (n++; w[n]; n++) {
			if (w[n] == '[')
				depth++;
			else if (w[n] == ']' && depth-- == 0)
				break;
		}
		if (!w[n])
			return 0;
		n++;
	}
	return n && (w[n] == '=' || (w[n] == '+' && w[n + 1] == '='));
}

static int valid_fname(const char *w)
{
	return *w && plain_word(w) && !strchr(w, '=') && !is_reserved(w);
}

static int compound_start(struct tok *t)
{
	static const char *const w[] = { "if", "while", "until", "for", "select", "case", "{", "[[", NULL };
	int i;
	if (t->type == T_LPAREN || t->type == T_ARITH)
		return 1;
	for (i = 0; t->type == T_WORD && w[i]; i++)
		if (!strcmp(w[i], t->text))
			return 1;
	return 0;
}

static struct node *parse_compound_body(struct parser *p)
{
	struct node *n;
	struct tok *t = peek(p, 1);
	if (t->type == T_EOF)
		incomplete(p);
	if (!compound_start(t))
		syntax(p);
	n = parse_command(p);
	return n;
}

static struct node *parse_simple(struct parser *p)
{
	struct pvec words = { 0 }, assigns = { 0 }, redirs = { 0 };
	struct node *n = mk(p, N_SIMPLE), *f;
	struct tok *t;
	char *w;

	for (;;) {
		t = peek(p, words.n == 0);
		if (t->type == T_REDIR) {
			parse_redir(p, &redirs);
			continue;
		}
		if (t->type != T_WORD)
			break;
		w = t->text;
		if (words.n == 0 && is_assignment(w)) {
			vpush(&assigns, w);
			consume(p);
			continue;
		}
		vpush(&words, w);
		consume(p);
		if (words.n == 1 && !assigns.n && !redirs.n && peek(p, 0)->type == T_LPAREN && valid_fname(w)) {
			consume(p);
			expect(p, T_RPAREN);
			skip_newlines(p);
			f = mk(p, N_FUNC);
			f->name = w;
			f->a = parse_compound_body(p);
			free(words.v);
			return f;
		}
	}
	if (!words.n && !assigns.n && !redirs.n) {
		if (t->type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	n->nwords = words.n;
	n->words = vfinish(p, &words);
	n->nassigns = assigns.n;
	n->assigns = vfinish(p, &assigns);
	n->nredirs = redirs.n;
	n->redirs = vfinish(p, &redirs);
	return n;
}

static struct node *parse_if(struct parser *p)
{
	struct node *n = mk(p, N_IF), *tail = n, *m;
	consume(p);
	n->a = parse_list(p);
	expect_word(p, "then");
	n->b = parse_list(p);
	for (;;) {
		if (at_word(p, "elif")) {
			consume(p);
			m = mk(p, N_IF);
			m->a = parse_list(p);
			expect_word(p, "then");
			m->b = parse_list(p);
			tail->c = m;
			tail = m;
			continue;
		}
		if (at_word(p, "else")) {
			consume(p);
			tail->c = parse_list(p);
		}
		break;
	}
	expect_word(p, "fi");
	return n;
}

static struct node *parse_loop(struct parser *p, int type)
{
	struct node *n = mk(p, type);
	consume(p);
	n->a = parse_list(p);
	expect_word(p, "do");
	n->b = parse_list(p);
	expect_word(p, "done");
	return n;
}

static struct node *parse_do_done(struct parser *p)
{
	struct node *body;
	skip_newlines(p);
	if (at_word(p, "{")) {
		consume(p);
		body = parse_list(p);
		expect_word(p, "}");
		return body;
	}
	expect_word(p, "do");
	body = parse_list(p);
	expect_word(p, "done");
	return body;
}

static struct node *parse_for(struct parser *p, int type)
{
	struct node *n;
	struct pvec words = { 0 };
	struct tok *t;
	char *text, *a, *b;

	consume(p);
	t = peek(p, 0);
	if (t->type == T_ARITH && type == N_FOR) {
		n = mk(p, N_FORA);
		text = t->text;
		consume(p);
		a = strchr(text, ';');
		b = a ? strchr(a + 1, ';') : NULL;
		if (!b) {
			report(p, "syntax error: `%s' needs three expressions", "for ((");
			longjmp(p->jb, P_ERROR);
		}
		n->words = arena_alloc(p->arena, 3 * sizeof *n->words);
		n->words[0] = arena_strndup(p->arena, text, a - text);
		n->words[1] = arena_strndup(p->arena, a + 1, b - a - 1);
		n->words[2] = arena_strndup(p->arena, b + 1, strlen(b + 1));
		n->nwords = 3;
		if (peek(p, 0)->type == T_SEMI)
			consume(p);
		n->a = parse_do_done(p);
		return n;
	}
	if (t->type != T_WORD || !is_name(t->text)) {
		if (t->type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	n = mk(p, type);
	n->name = t->text;
	n->nwords = -1;
	consume(p);
	t = peek(p, 0);
	if (t->type == T_SEMI) {
		consume(p);
	} else {
		skip_newlines(p);
		if (at_word(p, "in")) {
			consume(p);
			while ((t = peek(p, 0))->type == T_WORD) {
				vpush(&words, t->text);
				consume(p);
			}
			if (t->type != T_SEMI && t->type != T_NEWLINE) {
				free(words.v);
				if (t->type == T_EOF)
					incomplete(p);
				syntax(p);
			}
			consume(p);
			n->nwords = words.n;
			n->words = vfinish(p, &words);
		}
	}
	n->a = parse_do_done(p);
	return n;
}

static struct node *parse_case(struct parser *p)
{
	struct node *n = mk(p, N_CASE);
	struct pvec items = { 0 }, pats;
	struct caseitem *it;
	struct tok *t;
	int i;

	consume(p);
	t = peek(p, 0);
	if (t->type != T_WORD) {
		if (t->type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	n->name = t->text;
	consume(p);
	skip_newlines(p);
	expect_word(p, "in");
	for (;;) {
		skip_newlines(p);
		if (at_word(p, "esac"))
			break;
		if (peek(p, 0)->type == T_LPAREN)
			consume(p);
		memset(&pats, 0, sizeof pats);
		for (;;) {
			t = peek(p, 0);
			if (t->type != T_WORD) {
				free(pats.v);
				if (t->type == T_EOF)
					incomplete(p);
				syntax(p);
			}
			vpush(&pats, t->text);
			consume(p);
			if (peek(p, 0)->type != T_PIPE)
				break;
			consume(p);
		}
		expect(p, T_RPAREN);
		it = arena_alloc(p->arena, sizeof *it);
		it->npats = pats.n;
		it->pats = vfinish(p, &pats);
		skip_newlines(p);
		if (peek(p, 0)->type != T_DSEMI && !at_word(p, "esac"))
			it->body = parse_list(p);
		vpush(&items, it);
		if (peek(p, 0)->type == T_DSEMI) {
			it->next = p->tok.fd;
			consume(p);
			continue;
		}
		if (at_word(p, "esac"))
			break;
		free(items.v);
		if (p->tok.type == T_EOF)
			incomplete(p);
		syntax(p);
	}
	consume(p);
	n->nitems = items.n;
	n->items = arena_alloc(p->arena, (items.n ? items.n : 1) * sizeof *n->items);
	for (i = 0; i < items.n; i++)
		n->items[i] = *(struct caseitem *)items.v[i];
	free(items.v);
	return n;
}

static char *scan_regex(struct parser *p)
{
	struct sbuf b = { 0 };
	char *w;
	int depth = 0, c;
	while ((c = peekc(p)) == ' ' || c == '\t')
		advance(p);
	for (;;) {
		c = peekc(p);
		if (c < 0 || ((c == ' ' || c == '\t' || c == '\n') && !depth))
			break;
		if (c == '\\') {
			put_adv(p, &b);
			if (peekc(p) >= 0)
				put_adv(p, &b);
		} else if (c == '\'') {
			scan_squote(p, &b);
		} else if (c == '"') {
			scan_dq(p, &b);
		} else if (c == '$') {
			put_adv(p, &b);
			scan_dollar(p, &b);
		} else {
			if (c == '(')
				depth++;
			else if (c == ')' && depth)
				depth--;
			put_adv(p, &b);
		}
	}
	if (!b.len) {
		free(b.s);
		syntax(p);
	}
	w = arena_strndup(p->arena, b.s, b.len);
	free(b.s);
	return w;
}

static struct node *parse_cond(struct parser *p)
{
	struct node *n = mk(p, N_COND);
	struct pvec items = { 0 };
	struct tok *t;
	char *s = NULL;

	consume(p);
	for (;;) {
		p->extglob = items.n && (!strcmp(s, "=") || !strcmp(s, "==") || !strcmp(s, "!="));
		t = peek(p, 0);
		p->extglob = 0;
		if (t->type == T_WORD && !strcmp(t->text, "]]")) {
			consume(p);
			break;
		}
		switch (t->type) {
		case T_WORD: s = t->text; break;
		case T_AND: s = "\001&&"; break;
		case T_OR: s = "\001||"; break;
		case T_LPAREN: s = "\001("; break;
		case T_RPAREN: s = "\001)"; break;
		case T_REDIR:
			if (t->rtype == R_IN && t->fd == 0)
				s = "\001<";
			else if (t->rtype == R_OUT && t->fd == 1)
				s = "\001>";
			else
				syntax(p);
			break;
		case T_EOF:
			free(items.v);
			incomplete(p);
			break;
		default:
			free(items.v);
			syntax(p);
		}
		vpush(&items, s);
		consume(p);
		if (t->type == T_WORD && !strcmp(s, "=~"))
			vpush(&items, scan_regex(p));
	}
	if (!items.n) {
		report(p, "syntax error in conditional expression%s", "");
		longjmp(p->jb, P_ERROR);
	}
	n->nwords = items.n;
	n->words = vfinish(p, &items);
	return n;
}

static struct node *parse_command_inner(struct parser *p, struct tok *t, const char *sw, int sl);

static struct node *parse_command(struct parser *p)
{
	struct tok *t = peek(p, 1);
	struct node *n;
	const char *sw = p->cword;
	int sl = p->cline;

	if (++p->depth > 1000) {
		report(p, "%s", "maximum nesting level exceeded");
		longjmp(p->jb, P_ERROR);
	}
	n = parse_command_inner(p, t, sw, sl);
	p->depth--;
	return n;
}

static struct node *parse_coproc(struct parser *p)
{
	struct node *n = mk(p, N_COPROC);
	struct tok *t;
	char *first, **words;
	consume(p);
	n->name = "COPROC";
	t = peek(p, 1);
	if (t->type != T_WORD || compound_start(t) || !is_name(t->text)) {
		n->a = parse_command(p);
		return n;
	}
	first = t->text;
	consume(p);
	t = peek(p, 1);
	if (compound_start(t)) {
		n->name = first;
		n->a = parse_command(p);
		return n;
	}
	if (t->type == T_WORD || t->type == T_REDIR)
		n->a = parse_simple(p);
	else
		n->a = mk(p, N_SIMPLE);
	words = arena_alloc(p->arena, (n->a->nwords + 1) * sizeof *words);
	words[0] = first;
	if (n->a->nwords)
		memcpy(words + 1, n->a->words, n->a->nwords * sizeof *words);
	n->a->words = words;
	n->a->nwords++;
	return n;
}

static struct node *parse_command_inner(struct parser *p, struct tok *t, const char *sw, int sl)
{
	struct node *n;
	const char *w;

	if (t->type == T_EOF)
		incomplete(p);
	if (t->type == T_LPAREN) {
		consume(p);
		n = mk(p, N_SUBSHELL);
		n->a = parse_list(p);
		expect(p, T_RPAREN);
		parse_redirs(p, n);
		return n;
	}
	if (t->type == T_ARITH) {
		n = mk(p, N_ARITH);
		n->name = t->text;
		consume(p);
		parse_redirs(p, n);
		return n;
	}
	if (t->type == T_REDIR)
		return parse_simple(p);
	if (t->type != T_WORD)
		syntax(p);
	w = t->text;
	if (!strcmp(w, "if") || !strcmp(w, "while") || !strcmp(w, "until") || !strcmp(w, "for") ||
	    !strcmp(w, "select") || !strcmp(w, "case") || !strcmp(w, "{")) {
		p->cword = w;
		p->cline = p->line;
	}
	if (!strcmp(w, "if"))
		n = parse_if(p);
	else if (!strcmp(w, "while"))
		n = parse_loop(p, N_WHILE);
	else if (!strcmp(w, "until"))
		n = parse_loop(p, N_UNTIL);
	else if (!strcmp(w, "for"))
		n = parse_for(p, N_FOR);
	else if (!strcmp(w, "select"))
		n = parse_for(p, N_SELECT);
	else if (!strcmp(w, "coproc"))
		return parse_coproc(p);
	else if (!strcmp(w, "case"))
		n = parse_case(p);
	else if (!strcmp(w, "[["))
		n = parse_cond(p);
	else if (!strcmp(w, "{")) {
		consume(p);
		n = mk(p, N_BRACE);
		n->a = parse_list(p);
		expect_word(p, "}");
	} else if (!strcmp(w, "function")) {
		consume(p);
		t = peek(p, 0);
		if (t->type != T_WORD || !valid_fname(t->text)) {
			if (t->type == T_EOF)
				incomplete(p);
			syntax(p);
		}
		n = mk(p, N_FUNC);
		n->name = t->text;
		consume(p);
		if (peek(p, 0)->type == T_LPAREN) {
			consume(p);
			expect(p, T_RPAREN);
		}
		skip_newlines(p);
		n->a = parse_compound_body(p);
		return n;
	} else if (!strcmp(w, "then") || !strcmp(w, "elif") || !strcmp(w, "else") || !strcmp(w, "fi") ||
		   !strcmp(w, "do") || !strcmp(w, "done") || !strcmp(w, "esac") || !strcmp(w, "}") ||
		   !strcmp(w, "]]")) {
		syntax(p);
		return NULL;
	} else {
		return parse_simple(p);
	}
	p->cword = sw;
	p->cline = sl;
	parse_redirs(p, n);
	return n;
}

static void merge_stderr(struct parser *p, struct node *n)
{
	struct redir **v, *r = arena_alloc(p->arena, sizeof *r);
	r->fd = 2;
	r->type = R_DUPOUT;
	r->word = arena_strndup(p->arena, "1", 1);
	v = arena_alloc(p->arena, (n->nredirs + 1) * sizeof *v);
	if (n->nredirs)
		memcpy(v, n->redirs, n->nredirs * sizeof *v);
	v[n->nredirs++] = r;
	n->redirs = v;
}

static struct node *parse_pipeline(struct parser *p)
{
	struct node *n, *timed = NULL;
	struct tok *t;
	int bang = 0, line;
	while (at_word(p, "!") || (!timed && at_word(p, "time"))) {
		if (*p->tok.text == '!') {
			bang = !bang;
			consume(p);
			continue;
		}
		consume(p);
		timed = mk(p, N_TIME);
		t = peek(p, 1);
		if (t->type == T_WORD && !strcmp(t->text, "-p")) {
			timed->nitems = 1;
			consume(p);
			t = peek(p, 1);
		}
		if (t->type == T_WORD && !strcmp(t->text, "--")) {
			consume(p);
			t = peek(p, 1);
		}
		if (t->type != T_WORD && t->type != T_LPAREN && t->type != T_ARITH && t->type != T_REDIR)
			return timed;
	}
	n = parse_command(p);
	while (peek(p, 0)->type == T_PIPE) {
		if (p->tok.fd)
			merge_stderr(p, n->type == N_PIPE ? n->b : n);
		consume(p);
		skip_newlines(p);
		line = n->line;
		n = mk2(p, N_PIPE, n, parse_command(p));
		n->line = line;
	}
	if (bang)
		n = mk2(p, N_NOT, n, NULL);
	if (timed) {
		timed->a = n;
		return timed;
	}
	return n;
}

static struct node *parse_and_or(struct parser *p)
{
	struct node *n = parse_pipeline(p);
	struct tok *t;
	int type;
	for (;;) {
		t = peek(p, 0);
		if (t->type != T_AND && t->type != T_OR)
			return n;
		type = t->type == T_AND ? N_AND : N_OR;
		consume(p);
		skip_newlines(p);
		n = mk2(p, type, n, parse_pipeline(p));
	}
}

int parse_next(struct parser *p, struct arena *a, struct node **out)
{
	struct node *n, *m;
	struct tok *t;
	int r;

	p->arena = a;
	p->depth = 0;
	p->extglob = 0;
	*out = NULL;
	if ((r = setjmp(p->jb))) {
		p->have = 0;
		p->nhere = 0;
		if (r == P_INCOMPLETE && p->quiet == 0) {
			if (p->match) {
				char m[2] = { (char)p->match, 0 };
				p->line = p->mline;
				report(p, "unexpected EOF while looking for matching `%s'", m);
			} else if (p->cword) {
				char m[96];
				snprintf(m, sizeof m, "%s' command on line %d", p->cword, p->cline);
				report(p, "syntax error: unexpected end of file from `%s", m);
			} else {
				report(p, "syntax error: unexpected end of file%s", "");
			}
		}
		p->match = 0;
		p->cword = NULL;
		return r;
	}
	for (;;) {
		t = peek(p, 1);
		if (t->type != T_NEWLINE)
			break;
		consume(p);
	}
	if (t->type == T_EOF)
		return P_EOF;
	n = NULL;
	for (;;) {
		m = parse_and_or(p);
		t = peek(p, 0);
		if (t->type == T_AMP)
			m = mk2(p, N_BG, m, NULL);
		n = n ? mk2(p, N_SEQ, n, m) : m;
		if (t->type != T_SEMI && t->type != T_AMP)
			break;
		consume(p);
		t = peek(p, 1);
		if (t->type == T_NEWLINE || t->type == T_EOF)
			break;
	}
	t = peek(p, 0);
	if (t->type == T_NEWLINE)
		consume(p);
	else if (t->type != T_EOF)
		syntax(p);
	*out = n;
	return P_OK;
}
