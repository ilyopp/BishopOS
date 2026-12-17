#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsh.h"

struct pr {
	struct sbuf out;
	struct redir **here;
	int nhere, chere;
};

static void indent(struct pr *p, int n)
{
	while (n-- > 0)
		sb_putc(&p->out, ' ');
}

static void raw(struct pr *p, const char *w)
{
	if (*w == '\001')
		w++;
	for (; *w; w++)
		if (*w != '\002' && *w != '\003')
			sb_putc(&p->out, *w);
}

static void node(struct pr *p, struct node *n, int ind);

static void redirs(struct pr *p, struct node *n)
{
	static const char *const ops[] = { "<", ">", ">>", "<&", ">&", "<>", "<<", "<<<", "&>", "&>>", ">|" };
	struct redir *r;
	int i, def;
	for (i = 0; i < n->nredirs; i++) {
		r = n->redirs[i];
		def = (r->type == R_IN || r->type == R_DUPIN || r->type == R_RDWR || r->type == R_HEREDOC ||
		       r->type == R_HERESTR) ? 0 : 1;
		sb_putc(&p->out, ' ');
		if (r->var) {
			sb_putc(&p->out, '{');
			sb_puts(&p->out, r->var);
			sb_putc(&p->out, '}');
		} else if ((r->fd != def || ((r->type == R_DUPIN || r->type == R_DUPOUT) && strchr("0123456789-", *r->word))) && r->type != R_BOTH && r->type != R_BOTHAPP) {
			char buf[16];
			snprintf(buf, sizeof buf, "%d", r->fd);
			sb_puts(&p->out, buf);
		}
		sb_puts(&p->out, ops[r->type]);
		if (r->type == R_HEREDOC) {
			if (r->strip)
				sb_putc(&p->out, '-');
			if (r->quoted)
				sb_putc(&p->out, '\'');
			sb_puts(&p->out, r->word);
			if (r->quoted)
				sb_putc(&p->out, '\'');
			if (p->nhere == p->chere) {
				p->chere = p->chere ? p->chere * 2 : 4;
				p->here = xrealloc(p->here, p->chere * sizeof *p->here);
			}
			p->here[p->nhere++] = r;
			continue;
		}
		if (r->type != R_DUPIN && r->type != R_DUPOUT)
			sb_putc(&p->out, ' ');
		raw(p, r->word);
	}
}

static void flush_here(struct pr *p)
{
	int i;
	for (i = 0; i < p->nhere; i++) {
		sb_putc(&p->out, '\n');
		sb_puts(&p->out, p->here[i]->body);
		sb_puts(&p->out, p->here[i]->word);
	}
	if (p->nhere)
		sb_putc(&p->out, '\n');
	p->nhere = 0;
}

static void words(struct pr *p, char **w, int n, const char *sep)
{
	int i;
	for (i = 0; i < n; i++) {
		if (i)
			sb_puts(&p->out, sep);
		raw(p, w[i]);
	}
}

static void flatten(struct node *n, struct node ***v, int *cnt, int *cap)
{
	if (!n)
		return;
	if (n->type == N_SEQ) {
		flatten(n->a, v, cnt, cap);
		flatten(n->b, v, cnt, cap);
		return;
	}
	if (*cnt == *cap) {
		*cap = *cap ? *cap * 2 : 8;
		*v = xrealloc(*v, *cap * sizeof **v);
	}
	(*v)[(*cnt)++] = n;
}

static void list(struct pr *p, struct node *n, int ind, int trailing)
{
	struct node **v = NULL;
	int cnt = 0, cap = 0, i, inline_next = 0, after_here = 0;
	flatten(n, &v, &cnt, &cap);
	for (i = 0; i < cnt; i++) {
		if (!inline_next)
			indent(p, ind);
		inline_next = 0;
		if (v[i]->type == N_BG) {
			node(p, v[i]->a, ind);
			sb_puts(&p->out, " &");
			if (i + 1 < cnt && !p->nhere) {
				sb_putc(&p->out, ' ');
				inline_next = 1;
				continue;
			}
		} else {
			node(p, v[i], ind);
			if ((i + 1 < cnt || trailing) && !p->nhere && !after_here)
				sb_putc(&p->out, ';');
		}
		after_here = 0;
		if (p->nhere) {
			flush_here(p);
			after_here = 1;
			if (i + 1 < cnt)
				sb_putc(&p->out, '\n');
			continue;
		}
		if (i + 1 < cnt || trailing)
			sb_putc(&p->out, '\n');
	}
	free(v);
}

static void inline_list(struct pr *p, struct node *n)
{
	struct node **v = NULL;
	int cnt = 0, cap = 0, i;
	flatten(n, &v, &cnt, &cap);
	for (i = 0; i < cnt; i++) {
		if (i)
			sb_puts(&p->out, "; ");
		node(p, v[i]->type == N_BG ? v[i]->a : v[i], 0);
		if (v[i]->type == N_BG)
			sb_puts(&p->out, " &");
	}
	free(v);
}

static void body(struct pr *p, struct node *n, int ind)
{
	list(p, n, ind, 1);
	if (!p->out.len || p->out.s[p->out.len - 1] != '\n')
		sb_putc(&p->out, '\n');
}

static void trimmed(struct pr *p, const char *s)
{
	const char *e = s + strlen(s);
	while (*s == ' ' || *s == '\t')
		s++;
	while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
		e--;
	sb_put(&p->out, s, e - s);
}

static void node(struct pr *p, struct node *n, int ind)
{
	int i;
	if (!n)
		return;
	switch (n->type) {
	case N_SIMPLE:
		words(p, n->assigns, n->nassigns, " ");
		if (n->nassigns && n->nwords)
			sb_putc(&p->out, ' ');
		words(p, n->words, n->nwords, " ");
		if (!n->nwords && !n->nassigns) {
			size_t rs = p->out.len;
			redirs(p, n);
			if (p->out.len > rs) {
				memmove(p->out.s + rs, p->out.s + rs + 1, p->out.len - rs - 1);
				p->out.len--;
			}
			return;
		}
		break;
	case N_PIPE:
		node(p, n->a, ind);
		sb_puts(&p->out, " | ");
		node(p, n->b, ind);
		return;
	case N_AND:
	case N_OR:
		node(p, n->a, ind);
		sb_puts(&p->out, n->type == N_AND ? " && " : " || ");
		node(p, n->b, ind);
		return;
	case N_TIME:
		sb_puts(&p->out, n->nitems ? "time -p " : "time ");
		node(p, n->a, ind);
		return;
	case N_NOT:
		sb_puts(&p->out, "! ");
		node(p, n->a, ind);
		return;
	case N_BG:
		node(p, n->a, ind);
		sb_puts(&p->out, " &");
		return;
	case N_SEQ:
		list(p, n, ind, 0);
		return;
	case N_SUBSHELL:
		sb_puts(&p->out, "( ");
		{
			size_t start = p->out.len;
			list(p, n->a, ind, 0);
			memmove(p->out.s + start, p->out.s + start + ind, p->out.len - start - ind);
			p->out.len -= ind;
		}
		sb_puts(&p->out, " )");
		break;
	case N_BRACE:
		sb_puts(&p->out, "{ \n");
		list(p, n->a, ind + 4, 0);
		sb_putc(&p->out, '\n');
		indent(p, ind);
		sb_putc(&p->out, '}');
		break;
	case N_IF:
		sb_puts(&p->out, "if ");
		inline_list(p, n->a);
		sb_puts(&p->out, "; then\n");
		body(p, n->b, ind + 4);
		if (n->c) {
			indent(p, ind);
			sb_puts(&p->out, "else\n");
			body(p, n->c, ind + 4);
		}
		indent(p, ind);
		sb_puts(&p->out, "fi");
		break;
	case N_WHILE:
	case N_UNTIL:
		sb_puts(&p->out, n->type == N_WHILE ? "while " : "until ");
		inline_list(p, n->a);
		sb_puts(&p->out, "; do\n");
		body(p, n->b, ind + 4);
		indent(p, ind);
		sb_puts(&p->out, "done");
		break;
	case N_COPROC:
		sb_puts(&p->out, "coproc ");
		if (n->a->type != N_SIMPLE) {
			sb_puts(&p->out, n->name);
			sb_putc(&p->out, ' ');
		}
		node(p, n->a, ind);
		return;
	case N_FOR:
	case N_SELECT:
	case N_FORA:
		if (n->type != N_FORA) {
			sb_puts(&p->out, n->type == N_FOR ? "for " : "select ");
			sb_puts(&p->out, n->name);
			sb_puts(&p->out, " in ");
			if (n->nwords < 0)
				sb_puts(&p->out, "\"$@\"");
			else
				words(p, n->words, n->nwords, " ");
			sb_puts(&p->out, ";\n");
		} else {
			sb_puts(&p->out, "for ((");
			for (i = 0; i < 3; i++) {
				if (i)
					sb_puts(&p->out, "; ");
				trimmed(p, n->words[i]);
			}
			sb_puts(&p->out, "))\n");
		}
		indent(p, ind);
		sb_puts(&p->out, "do\n");
		body(p, n->a, ind + 4);
		indent(p, ind);
		sb_puts(&p->out, "done");
		break;
	case N_CASE:
		sb_puts(&p->out, "case ");
		raw(p, n->name);
		sb_puts(&p->out, " in \n");
		for (i = 0; i < n->nitems; i++) {
			indent(p, ind + 4);
			words(p, n->items[i].pats, n->items[i].npats, " | ");
			sb_puts(&p->out, ")\n");
			if (n->items[i].body) {
				list(p, n->items[i].body, ind + 8, 0);
				if (!p->nhere)
					sb_putc(&p->out, '\n');
			} else {
				sb_putc(&p->out, '\n');
			}
			indent(p, ind + 4);
			sb_puts(&p->out, n->items[i].next == 1 ? ";&\n" : n->items[i].next == 2 ? ";;&\n" : ";;\n");
		}
		indent(p, ind);
		sb_puts(&p->out, "esac");
		break;
	case N_FUNC:
		if (ind)
			sb_puts(&p->out, "function ");
		sb_puts(&p->out, n->name);
		sb_puts(&p->out, " () \n");
		indent(p, ind);
		sb_puts(&p->out, "{ \n");
		if (n->a && n->a->type == N_BRACE) {
			list(p, n->a->a, ind + 4, 0);
		} else {
			indent(p, ind + 4);
			node(p, n->a, ind + 4);
		}
		sb_putc(&p->out, '\n');
		indent(p, ind);
		sb_putc(&p->out, '}');
		if (n->a && n->a->type == N_BRACE)
			redirs(p, n->a);
		return;
	case N_ARITH:
		sb_puts(&p->out, "(( ");
		trimmed(p, n->name);
		sb_puts(&p->out, " ))");
		break;
	case N_COND:
		sb_puts(&p->out, "[[ ");
		words(p, n->words, n->nwords, " ");
		sb_puts(&p->out, " ]]");
		break;
	}
	redirs(p, n);
}

char *func_text(const char *name, struct node *fn)
{
	struct pr p;
	struct node f;
	memset(&p, 0, sizeof p);
	memset(&f, 0, sizeof f);
	f.type = N_FUNC;
	f.name = (char *)name;
	f.a = fn;
	node(&p, &f, 0);
	if (p.nhere)
		flush_here(&p);
	free(p.here);
	sb_putc(&p.out, '\n');
	return sb_take(&p.out);
}

char *node_line(struct node *n)
{
	struct pr p;
	memset(&p, 0, sizeof p);
	inline_list(&p, n);
	free(p.here);
	sb_putc(&p.out, 0);
	p.out.len--;
	return sb_take(&p.out);
}

char *head_line(struct node *n)
{
	struct pr p;
	memset(&p, 0, sizeof p);
	if (n->type == N_CASE) {
		sb_puts(&p.out, "case ");
		raw(&p, n->name);
		sb_puts(&p.out, " in");
	} else {
		sb_puts(&p.out, "for ");
		sb_puts(&p.out, n->name);
		sb_puts(&p.out, " in ");
		if (n->nwords < 0)
			sb_puts(&p.out, "\"$@\"");
		else
			words(&p, n->words, n->nwords, " ");
	}
	return sb_take(&p.out);
}
