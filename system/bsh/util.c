#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include "bsh.h"

struct chunk {
	struct chunk *next;
	size_t used;
	size_t size;
	size_t pad;
	char data[];
};

static void oom(void)
{
	write(2, "bsh: out of memory\n", 19);
	_exit(2);
}

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		oom();
	return p;
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p)
		oom();
	return p;
}

char *xstrndup(const char *s, size_t n)
{
	char *d = xmalloc(n + 1);
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

char *xstrdup(const char *s)
{
	return xstrndup(s, strlen(s));
}

void strv_push(struct strv *v, char *s)
{
	if (v->n + 2 > v->cap) {
		v->cap = v->cap ? v->cap * 2 : 8;
		v->v = xrealloc(v->v, v->cap * sizeof *v->v);
	}
	v->v[v->n++] = s;
	v->v[v->n] = NULL;
}

void strv_free(struct strv *v)
{
	int i;
	for (i = 0; i < v->n; i++)
		free(v->v[i]);
	free(v->v);
	v->v = NULL;
	v->n = v->cap = 0;
}

void sb_put(struct sbuf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

void sb_putc(struct sbuf *b, char c)
{
	sb_put(b, &c, 1);
}

void sb_puts(struct sbuf *b, const char *s)
{
	sb_put(b, s, strlen(s));
}

char *sb_take(struct sbuf *b)
{
	char *s = b->s ? b->s : xstrdup("");
	b->s = NULL;
	b->len = b->cap = 0;
	return s;
}

void *arena_alloc(struct arena *a, size_t n)
{
	struct chunk *c = a->head;
	void *p;
	size_t size;

	n = (n + 15) & ~(size_t)15;
	if (!c || c->used + n > c->size) {
		size = n > 16384 ? n : 16384;
		c = xmalloc(sizeof *c + size);
		c->size = size;
		c->used = 0;
		c->next = a->head;
		a->head = c;
	}
	p = c->data + c->used;
	c->used += n;
	memset(p, 0, n);
	return p;
}

char *arena_strndup(struct arena *a, const char *s, size_t n)
{
	char *d = arena_alloc(a, n + 1);
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

void arena_free(struct arena *a)
{
	struct chunk *c;
	while ((c = a->head)) {
		a->head = c->next;
		free(c);
	}
}

int name_len(const char *s)
{
	int n = 0;
	if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_'))
		return 0;
	while ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') ||
	       (s[n] >= '0' && s[n] <= '9') || s[n] == '_')
		n++;
	return n;
}

int is_name(const char *s)
{
	int n = name_len(s);
	return n && !s[n];
}

int write_all(int fd, const char *s, size_t n)
{
	ssize_t w;
	while (n) {
		w = write(fd, s, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		s += w;
		n -= w;
	}
	return 0;
}

int has_ctrl(const char *s)
{
	for (; *s; s++)
		if ((unsigned char)*s < 32 || *s == 127)
			return 1;
	return 0;
}

char *ansi_quote(const char *s)
{
	static const char from[] = "\a\b\t\n\v\f\r\033", to[] = "abtnvfrE";
	struct sbuf b = { 0 };
	const char *k;
	char o[8];
	sb_puts(&b, "$'");
	for (; *s; s++) {
		if ((k = strchr(from, *s))) {
			sb_putc(&b, '\\');
			sb_putc(&b, to[k - from]);
		} else if ((unsigned char)*s < 32 || *s == 127) {
			snprintf(o, sizeof o, "\\%03o", (unsigned char)*s);
			sb_puts(&b, o);
		} else {
			if (*s == '\'' || *s == '\\')
				sb_putc(&b, '\\');
			sb_putc(&b, *s);
		}
	}
	sb_putc(&b, '\'');
	return sb_take(&b);
}

char *single_quote(const char *s)
{
	struct sbuf b = { 0 };
	sb_putc(&b, '\'');
	for (; *s; s++) {
		if (*s == '\'')
			sb_puts(&b, "'\\''");
		else
			sb_putc(&b, *s);
	}
	sb_putc(&b, '\'');
	return sb_take(&b);
}

char *full_quote(const char *s)
{
	return has_ctrl(s) ? ansi_quote(s) : single_quote(s);
}

char *shell_quote(const char *s)
{
	const char *p;
	if (*s && !strpbrk(s, " '\"\\|&;()<>!{}*[]?^$`") && *s != '#' && !has_ctrl(s)) {
		for (p = s; (p = strchr(p, '~')) && p != s && p[-1] != '=' && p[-1] != ':'; p++)
			;
		if (!p)
			return xstrdup(s);
	}
	return full_quote(s);
}

const char *err_name;
int err_line;

void sherr(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	int n;
	if (interactive)
		n = snprintf(buf, sizeof buf, "bsh: ");
	else if (err_name)
		n = snprintf(buf, sizeof buf, "%s: line %d: ", err_name, err_line);
	else if (err_line)
		n = snprintf(buf, sizeof buf, "%s: line %d: ", shell_name, err_line);
	else
		n = 0;
	va_start(ap, fmt);
	vsnprintf(buf + n, sizeof buf - n, fmt, ap);
	va_end(ap);
	write_all(2, buf, strlen(buf));
}

int term_width(void)
{
	struct winsize ws;
	const char *c = var_get("COLUMNS");
	int n = c ? atoi(c) : 0;
	if (n > 0)
		return n;
	return ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_col ? ws.ws_col : 80;
}
