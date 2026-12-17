#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include "bsh.h"

#define UNDO_MAX 128
#define SEQ_MAX 32

enum {
	E_ABORT, E_ACCEPT, E_BACK_CHAR, E_BACK_DEL, E_BACK_KILL_LINE, E_BACK_KILL_WORD, E_BACK_WORD, E_HIST_FIRST,
	E_LINE_START, E_PASTE, E_CAPITAL, E_CLEAR, E_COMPLETE, E_DELETE, E_DEL_SPACE, E_DOWNCASE, E_EDIT, E_HIST_LAST,
	E_EOF, E_LINE_END, E_CHAR, E_WORD, E_HIST_EXPAND, E_SEARCH_BACK, E_SEARCH_FORW, E_COMMENT, E_KILL_LINE,
	E_KILL_ALL, E_KILL_WORD, E_MENU, E_NEXT, E_LIST, E_PREV, E_QUOTED, E_REDRAW, E_ISEARCH, E_REVERT, E_SELF,
	E_SWAP, E_SWAP_WORDS, E_UNDO, E_DISCARD, E_RUBOUT, E_UPCASE, E_YANK, E_YANK_ARG, E_COUNT, E_MACRO, E_SHELL,
	E_NONE
};

static const char *const functions[E_COUNT] = {
	"abort", "accept-line", "backward-char", "backward-delete-char", "backward-kill-line", "backward-kill-word",
	"backward-word", "beginning-of-history", "beginning-of-line", "bracketed-paste-begin", "capitalize-word",
	"clear-screen", "complete", "delete-char", "delete-horizontal-space", "downcase-word",
	"edit-and-execute-command", "end-of-history", "end-of-file", "end-of-line", "forward-char", "forward-word",
	"history-expand-line", "history-search-backward", "history-search-forward", "insert-comment", "kill-line",
	"kill-whole-line", "kill-word", "menu-complete", "next-history", "possible-completions", "previous-history",
	"quoted-insert", "redraw-current-line", "reverse-search-history", "revert-line", "self-insert",
	"transpose-chars", "transpose-words", "undo", "unix-line-discard", "unix-word-rubout", "upcase-word", "yank",
	"yank-last-arg",
};

static const struct {
	const char *seq;
	unsigned char fn;
} defaults[] = {
	{ "\001", E_LINE_START }, { "\002", E_BACK_CHAR }, { "\004", E_DELETE }, { "\005", E_LINE_END },
	{ "\006", E_CHAR }, { "\007", E_ABORT }, { "\010", E_BACK_DEL }, { "\011", E_COMPLETE }, { "\012", E_ACCEPT },
	{ "\013", E_KILL_LINE }, { "\014", E_CLEAR }, { "\015", E_ACCEPT }, { "\016", E_NEXT }, { "\020", E_PREV },
	{ "\022", E_ISEARCH }, { "\024", E_SWAP }, { "\025", E_DISCARD }, { "\026", E_QUOTED }, { "\027", E_RUBOUT },
	{ "\030\005", E_EDIT }, { "\030\025", E_UNDO }, { "\031", E_YANK }, { "\037", E_UNDO }, { "\177", E_BACK_DEL },
	{ "\033b", E_BACK_WORD }, { "\033f", E_WORD }, { "\033d", E_KILL_WORD }, { "\033\177", E_BACK_KILL_WORD },
	{ "\033\010", E_BACK_KILL_WORD }, { "\033c", E_CAPITAL }, { "\033l", E_DOWNCASE }, { "\033u", E_UPCASE },
	{ "\033t", E_SWAP_WORDS }, { "\033.", E_YANK_ARG }, { "\033_", E_YANK_ARG }, { "\033?", E_LIST },
	{ "\033=", E_LIST }, { "\033<", E_HIST_FIRST }, { "\033>", E_HIST_LAST }, { "\033#", E_COMMENT },
	{ "\033^", E_HIST_EXPAND }, { "\033\\", E_DEL_SPACE }, { "\033r", E_REVERT }, { "\033p", E_SEARCH_BACK },
	{ "\033n", E_SEARCH_FORW }, { "\033[A", E_PREV }, { "\033[B", E_NEXT }, { "\033[C", E_CHAR },
	{ "\033[D", E_BACK_CHAR }, { "\033[H", E_LINE_START }, { "\033[F", E_LINE_END }, { "\033OA", E_PREV },
	{ "\033OB", E_NEXT }, { "\033OC", E_CHAR }, { "\033OD", E_BACK_CHAR }, { "\033OH", E_LINE_START },
	{ "\033OF", E_LINE_END }, { "\033[1~", E_LINE_START }, { "\033[7~", E_LINE_START }, { "\033[4~", E_LINE_END },
	{ "\033[8~", E_LINE_END }, { "\033[3~", E_DELETE }, { "\033[5~", E_SEARCH_BACK }, { "\033[6~", E_SEARCH_FORW },
	{ "\033[1;5C", E_WORD }, { "\033[1;5D", E_BACK_WORD }, { "\033[1;3C", E_WORD }, { "\033[1;3D", E_BACK_WORD },
	{ "\033[3;5~", E_KILL_WORD }, { "\033[200~", E_PASTE },
};

struct binding {
	char *seq;
	int len;
	int fn;
	char *text;
};

struct snap {
	char *text;
	size_t pos;
};

struct ed {
	struct sbuf b;
	size_t pos;
	const char *prompt;
	int row;
	int hidx;
	char *saved;
	int last;
	int arg_at;
	size_t arg_from;
	int col, rowend;
};

static struct termios raw, cooked;
static struct binding *binds;
static int nbinds, ready;
static struct snap undo[UNDO_MAX];
static int nundo;
static char *killed;
static struct sbuf queue;
static size_t qpos;
static int macros;
static volatile sig_atomic_t resized;

static struct {
	const char *name;
	int on;
	int *store;
} settings[] = {
	{ "bell-style", 1, NULL },
	{ "completion-ignore-case", 0, &completion_fold },
	{ "enable-bracketed-paste", 1, NULL },
	{ "mark-directories", 1, NULL },
	{ "show-all-if-ambiguous", 1, NULL },
};

#define BELL (settings[0].on)
#define PASTE (settings[2].on)
#define SLASH (settings[3].on)
#define SHOW (settings[4].on)

const char *edit_function(int i)
{
	return i < E_COUNT ? functions[i] : NULL;
}

static int function_id(const char *name)
{
	int i;
	for (i = 0; i < E_COUNT && strcmp(functions[i], name); i++)
		;
	return i == E_COUNT ? -1 : i;
}

static void bind_drop(int i)
{
	free(binds[i].seq);
	free(binds[i].text);
	binds[i] = binds[--nbinds];
}

static void bind_set(const char *seq, int len, int fn, const char *text)
{
	int i;
	for (i = 0; i < nbinds; i++)
		if (binds[i].len == len && !memcmp(binds[i].seq, seq, len)) {
			bind_drop(i);
			break;
		}
	if (fn == E_NONE)
		return;
	binds = xrealloc(binds, (nbinds + 1) * sizeof *binds);
	binds[nbinds].seq = xmalloc(len + 1);
	memcpy(binds[nbinds].seq, seq, len);
	binds[nbinds].seq[len] = 0;
	binds[nbinds].len = len;
	binds[nbinds].fn = fn;
	binds[nbinds++].text = text ? xstrdup(text) : NULL;
}

static const char *one_key(const char *p, struct sbuf *o)
{
	int ctrl = 0, meta = 0, c, n;
	for (;;) {
		if (p[0] == '\\' && (p[1] == 'C' || p[1] == 'M') && p[2] == '-') {
			if (p[1] == 'C')
				ctrl = 1;
			else
				meta = 1;
			p += 3;
			continue;
		}
		break;
	}
	c = (unsigned char)*p++;
	if (c == '\\' && *p) {
		c = (unsigned char)*p++;
		switch (c) {
		case 'e': c = 27; break;
		case 'a': c = 7; break;
		case 'b': c = 8; break;
		case 'd': c = 127; break;
		case 'f': c = 12; break;
		case 'n': c = 10; break;
		case 'r': c = 13; break;
		case 't': c = 9; break;
		case 'v': c = 11; break;
		case 'x':
			for (c = n = 0; n < 2 && strchr("0123456789abcdefABCDEF", *p) && *p; n++, p++)
				c = c * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
			break;
		default:
			if (c >= '0' && c <= '7')
				for (c -= '0', n = 1; n < 3 && *p >= '0' && *p <= '7'; n++)
					c = c * 8 + *p++ - '0';
		}
	}
	if (ctrl)
		c = c == '?' ? 127 : (c >= 'a' && c <= 'z' ? c - 32 : c) & 31;
	if (meta)
		sb_putc(o, 27);
	sb_putc(o, c);
	return p;
}

static void unescape(const char *s, const char *end, struct sbuf *o)
{
	while (s < end)
		s = one_key(s, o);
}

static const char *quoted_end(const char *p)
{
	for (p++; *p && *p != '"'; p++)
		if (*p == '\\' && p[1])
			p++;
	return *p ? p : NULL;
}

static int named_key(const char *s, size_t n, struct sbuf *o)
{
	static const struct {
		const char *name;
		char c;
	} names[] = { { "del", 127 }, { "rubout", 127 }, { "esc", 27 }, { "escape", 27 }, { "lfd", 10 },
		      { "newline", 10 }, { "ret", 13 }, { "return", 13 }, { "spc", 32 }, { "space", 32 }, { "tab", 9 } };
	int ctrl = 0, meta = 0, c = -1;
	size_t i, k;
	for (;;) {
		if (n > 8 && !strncasecmp(s, "control-", 8))
			ctrl = 1, k = 8;
		else if (n > 5 && !strncasecmp(s, "meta-", 5))
			meta = 1, k = 5;
		else if (n > 2 && (!strncasecmp(s, "C-", 2) || !strncasecmp(s, "M-", 2)))
			*s == 'C' || *s == 'c' ? (ctrl = 1) : (meta = 1), k = 2;
		else
			break;
		s += k;
		n -= k;
	}
	for (i = 0; i < sizeof names / sizeof *names; i++)
		if (strlen(names[i].name) == n && !strncasecmp(names[i].name, s, n))
			c = names[i].c;
	if (c < 0 && n == 1)
		c = (unsigned char)*s;
	if (c < 0)
		return -1;
	if (meta)
		sb_putc(o, 27);
	sb_putc(o, ctrl ? (c >= 'a' && c <= 'z' ? c - 32 : c) & 31 : c);
	return 0;
}

static int set_variable(const char *name, const char *val)
{
	size_t i;
	for (i = 0; i < sizeof settings / sizeof *settings; i++)
		if (!strcasecmp(settings[i].name, name)) {
			settings[i].on = !strcasecmp(val, "on") || !strcmp(val, "1") || (!i && strcasecmp(val, "none"));
			if (settings[i].store)
				*settings[i].store = settings[i].on;
		}
	return 0;
}

static int bind_line(const char *s, int shell, int quiet)
{
	struct sbuf seq = { 0 }, text = { 0 };
	const char *e, *v;
	char name[64], val[64];
	int fn, st = 0;
	s += strspn(s, " \t");
	if (!*s || *s == '#')
		return 0;
	if (!strncmp(s, "set ", 4)) {
		v = s + 4 + strspn(s + 4, " \t");
		e = v + strcspn(v, " \t");
		snprintf(name, sizeof name, "%.*s", (int)(e - v), v);
		v = e + strspn(e, " \t");
		snprintf(val, sizeof val, "%.*s", (int)strcspn(v, " \t\r"), v);
		set_variable(name, val);
		return 0;
	}
	if (*s == '"') {
		e = quoted_end(s);
		if (!e) {
			if (!quiet)
				sherr("bind: no closing `\"' in %s\n", s);
			return 1;
		}
		unescape(s + 1, e, &seq);
		v = e + 1;
	} else {
		v = strchr(s, ':');
		if (!v || named_key(s, v - s, &seq) < 0)
			v = "";
	}
	v += strspn(v, " \t");
	if (*v != ':' || !seq.len || seq.len > SEQ_MAX) {
		if (!quiet)
			sherr("bind: %s: cannot read the key sequence\n", s);
		free(seq.s);
		return 1;
	}
	v++;
	v += strspn(v, " \t");
	e = *v == '"' ? quoted_end(v) : NULL;
	if (shell) {
		if (e)
			sb_put(&text, v + 1, e - v - 1);
		bind_set(seq.s, seq.len, E_SHELL, e ? text.s : v);
	} else if (e) {
		unescape(v + 1, e, &text);
		bind_set(seq.s, seq.len, E_MACRO, text.s ? text.s : "");
	} else {
		snprintf(name, sizeof name, "%.*s", (int)strcspn(v, " \t"), v);
		fn = function_id(name);
		if (fn < 0) {
			if (!quiet)
				sherr("bind: `%s': unknown function name\n", name);
			st = 1;
		} else {
			bind_set(seq.s, seq.len, fn, NULL);
		}
	}
	free(seq.s);
	free(text.s);
	return st;
}

static int bind_file(const char *path)
{
	char *text, *p, *nl;
	const char *a;
	int skip = 0, depth = 0, on;
	if (read_file(path, &text) < 0)
		return -1;
	for (p = text; p; p = nl) {
		nl = strchr(p, '\n');
		if (nl)
			*nl++ = 0;
		p += strspn(p, " \t");
		if (!strncmp(p, "$if", 3)) {
			a = p + 3 + strspn(p + 3, " \t");
			on = !strncasecmp(a, "bsh", 3) || !strncmp(a, "mode=emacs", 10);
			depth++;
			if (!skip && !on)
				skip = depth;
		} else if (!strncmp(p, "$else", 5)) {
			skip = skip == depth ? 0 : skip ? skip : depth;
		} else if (!strncmp(p, "$endif", 6)) {
			if (skip == depth)
				skip = 0;
			depth -= depth > 0;
		} else if (!skip && *p != '$') {
			bind_line(p, 0, 1);
		}
	}
	free(text);
	return 0;
}

static void prepare(void)
{
	const char *rc, *home = var_get("HOME");
	struct sbuf b = { 0 };
	size_t i;
	if (ready)
		return;
	ready = 1;
	for (i = 0; i < sizeof defaults / sizeof *defaults; i++)
		bind_set(defaults[i].seq, strlen(defaults[i].seq), defaults[i].fn, NULL);
	if (!interactive)
		return;
	rc = var_get("INPUTRC");
	sb_puts(&b, rc ? rc : home ? home : "");
	if (!rc)
		sb_puts(&b, "/.inputrc");
	if (bind_file(b.s) < 0)
		bind_file("/etc/inputrc");
	free(b.s);
}

static void put_seq(const char *s, int len)
{
	int i;
	unsigned char c;
	putchar('"');
	for (i = 0; i < len; i++) {
		c = s[i];
		if (c == 27)
			printf("\\e");
		else if (c == 127)
			printf("\\C-?");
		else if (c < 32)
			printf("\\C-%c", c + 64 >= 'A' && c + 64 <= 'Z' ? c + 96 : c + 64);
		else if (c == '"' || c == '\\')
			printf("\\%c", c);
		else if (c > 127)
			printf("\\%03o", c);
		else
			putchar(c);
	}
	putchar('"');
}

static void bind_list(int kind)
{
	int f, i, hit;
	for (f = 0; f < E_COUNT && kind != 's' && kind != 'X'; f++) {
		for (i = hit = 0; i < nbinds; i++) {
			if (binds[i].fn != f)
				continue;
			if (kind == 'P')
				printf(hit ? ", " : "%s can be found on ", functions[f]);
			put_seq(binds[i].seq, binds[i].len);
			if (kind == 'p')
				printf(": %s\n", functions[f]);
			hit = 1;
		}
		if (kind == 'P')
			printf(hit ? ".\n" : "%s is not bound to any keys\n", functions[f]);
		else if (!hit)
			printf("# %s (not bound)\n", functions[f]);
	}
	for (i = 0; i < nbinds && (kind == 's' || kind == 'X'); i++) {
		if (binds[i].fn != (kind == 's' ? E_MACRO : E_SHELL))
			continue;
		put_seq(binds[i].seq, binds[i].len);
		printf(": ");
		if (kind == 's')
			put_seq(binds[i].text, strlen(binds[i].text));
		else
			printf("\"%s\"", binds[i].text);
		putchar('\n');
	}
}

int b_bind(int argc, char **argv)
{
	struct sbuf seq = { 0 };
	const char *c, *val, *text;
	int i, k, n, hit, shell = 0, st = 0;
	prepare();
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (strchr("pPsSX", *c)) {
				bind_list(*c == 'S' ? 's' : *c);
				continue;
			}
			if (*c == 'l') {
				for (k = 0; k < E_COUNT; k++)
					printf("%s\n", functions[k]);
				continue;
			}
			if (*c == 'v' || *c == 'V') {
				for (k = 0; k < (int)(sizeof settings / sizeof *settings); k++)
					printf("set %s %s\n", settings[k].name, settings[k].on ? "on" : "off");
				continue;
			}
			if (!strchr("mqurfx", *c)) {
				sherr("bind: -%c: invalid option\n", *c);
				return 2;
			}
			val = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : NULL;
			if (!val) {
				sherr("bind: -%c: option requires an argument\n", *c);
				return 2;
			}
			if (*c == 'x') {
				st |= bind_line(val, 1, 0);
				shell = 1;
			} else if (*c == 'r') {
				seq.len = 0;
				unescape(val, val + strlen(val), &seq);
				if (seq.len)
					bind_set(seq.s, seq.len, E_NONE, NULL);
			} else if (*c == 'f') {
				if (bind_file(val) < 0) {
					sherr("bind: %s: cannot read: %s\n", val, strerror(errno));
					st = 1;
				}
			} else if (*c != 'm') {
				n = function_id(val);
				if (n < 0) {
					sherr("bind: `%s': unknown function name\n", val);
					free(seq.s);
					return 1;
				}
				text = "%s can be invoked via ";
				for (k = nbinds - 1, hit = 0; k >= 0; k--) {
					if (binds[k].fn != n)
						continue;
					if (*c == 'u') {
						bind_drop(k);
						continue;
					}
					printf(hit++ ? ", " : text, val);
					put_seq(binds[k].seq, binds[k].len);
				}
				if (*c == 'q') {
					printf(hit ? ".\n" : "%s is not bound to any keys.\n", val);
					st |= !hit;
				}
			}
			break;
		}
	}
	for (; i < argc; i++)
		st |= bind_line(argv[i], shell, 0);
	free(seq.s);
	return st;
}

static void bell(void)
{
	if (BELL)
		write(2, "\a", 1);
}

static void on_resize(int sig)
{
	(void)sig;
	resized = 1;
}

static int key(int ms)
{
	struct pollfd pf = { 0, POLLIN, 0 };
	unsigned char c;
	ssize_t r;
	if (qpos < queue.len)
		return (unsigned char)queue.s[qpos++];
	queue.len = qpos = 0;
	if (ms >= 0) {
		r = poll(&pf, 1, ms);
		if (r == 0)
			return -3;
	} else {
		r = 1;
	}
	if (r > 0)
		r = read(0, &c, 1);
	if (r < 0 && errno == EINTR)
		return -2;
	if (r <= 0)
		return -1;
	macros = 0;
	return c;
}

static void unread(const char *s, size_t n)
{
	struct sbuf b = { 0 };
	sb_put(&b, s, n);
	if (qpos < queue.len)
		sb_put(&b, queue.s + qpos, queue.len - qpos);
	free(queue.s);
	queue = b;
	qpos = 0;
}

static int cell(const char *s, const char *end, size_t *n)
{
	unsigned char c = *s;
	unsigned cp = c;
	size_t k = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4, i;
	if (c < 32 || c == 127) {
		*n = 1;
		return 2;
	}
	if (k > 1) {
		cp = c & (0xFF >> (k + 1));
		for (i = 1; i < k && s + i < end && (s[i] & 0xC0) == 0x80; i++)
			cp = cp << 6 | (s[i] & 0x3F);
		k = i;
	}
	*n = k;
	if ((cp >= 0x300 && cp < 0x370) || (cp >= 0x200B && cp < 0x2010) || (cp >= 0xFE00 && cp < 0xFE10))
		return 0;
	if ((cp >= 0x1100 && cp < 0x1160) || (cp >= 0x2E80 && cp < 0xA4D0) || (cp >= 0xAC00 && cp < 0xD7A4) ||
	    (cp >= 0xF900 && cp < 0xFB00) || (cp >= 0xFE30 && cp < 0xFE70) || (cp >= 0xFF00 && cp < 0xFF61) ||
	    (cp >= 0x1F300 && cp < 0x1F650) || (cp >= 0x1F900 && cp < 0x1FA00) || (cp >= 0x20000 && cp < 0x3FFFE))
		return 2;
	return 1;
}

static void step(int w, int width, int *row, int *col)
{
	if (*col + w > width) {
		++*row;
		*col = 0;
	}
	*col += w;
	if (*col == width) {
		++*row;
		*col = 0;
	}
}

static void measure_prompt(const char *p, int width, int *row, int *col)
{
	const char *end = p + strlen(p);
	size_t n;
	while (p < end) {
		if (*p == 27 && p[1] == '[') {
			for (p += 2; *p && !(*p >= '@' && *p <= '~'); p++)
				;
			p += *p != 0;
		} else if (*p == 27 && p[1] == ']') {
			for (p += 2; *p && *p != 7 && !(*p == 27 && p[1] == '\\'); p++)
				;
			p += *p == 27 ? 2 : *p != 0;
		} else if (*p == 27 && p[1]) {
			p += 2;
		} else if (*p == '\n') {
			++*row;
			*col = 0;
			p++;
		} else if (*p == '\r') {
			*col = 0;
			p++;
		} else if (*p == '\t') {
			*col = (*col | 7) + 1;
			p++;
		} else if ((unsigned char)*p < 32) {
			p++;
		} else {
			int w = cell(p, end, &n);
			step(w, width, row, col);
			p += n;
		}
	}
}

static void draw(struct ed *e)
{
	struct sbuf o = { 0 };
	char num[32];
	int width = term_width(), row = 0, col = 0, crow = -1, ccol = 0, w;
	size_t i, n;
	if (e->row > 0) {
		snprintf(num, sizeof num, "\033[%dA", e->row);
		sb_puts(&o, num);
	}
	sb_puts(&o, "\r\033[J");
	sb_puts(&o, e->prompt);
	measure_prompt(e->prompt, width, &row, &col);
	for (i = 0; i < e->b.len; i += n) {
		if (i == e->pos) {
			crow = row;
			ccol = col;
		}
		if (e->b.s[i] == '\n') {
			n = 1;
			sb_puts(&o, "\r\n");
			row++;
			col = 0;
			continue;
		}
		w = cell(e->b.s + i, e->b.s + e->b.len, &n);
		if ((unsigned char)e->b.s[i] < 32 || e->b.s[i] == 127) {
			sb_putc(&o, '^');
			sb_putc(&o, e->b.s[i] ^ 64);
		} else {
			sb_put(&o, e->b.s + i, n);
		}
		step(w, width, &row, &col);
	}
	if (crow < 0) {
		crow = row;
		ccol = col;
	}
	if (!col && row && (!e->b.len || e->b.s[e->b.len - 1] != '\n'))
		sb_puts(&o, " \r\033[K");
	if (row > crow) {
		snprintf(num, sizeof num, "\033[%dA", row - crow);
		sb_puts(&o, num);
	}
	sb_putc(&o, '\r');
	if (ccol) {
		snprintf(num, sizeof num, "\033[%dC", ccol);
		sb_puts(&o, num);
	}
	write_all(2, o.s, o.len);
	free(o.s);
	e->row = crow;
	e->col = ccol;
	e->rowend = row;
}

static void leave_line(struct ed *e)
{
	size_t pos = e->pos;
	e->pos = e->b.len;
	if (pos != e->pos)
		draw(e);
	write(2, "\r\n", 2);
	e->pos = pos;
	e->row = 0;
}

static char *text_of(struct ed *e)
{
	return xstrndup(e->b.s ? e->b.s : "", e->b.len);
}

static void remember(struct ed *e)
{
	if (nundo && strlen(undo[nundo - 1].text) == e->b.len &&
	    (!e->b.len || !memcmp(undo[nundo - 1].text, e->b.s, e->b.len)))
		return;
	if (nundo == UNDO_MAX) {
		free(undo[0].text);
		memmove(undo, undo + 1, (UNDO_MAX - 1) * sizeof *undo);
		nundo--;
	}
	undo[nundo].text = text_of(e);
	undo[nundo++].pos = e->pos;
}

static void forget(void)
{
	while (nundo)
		free(undo[--nundo].text);
}

static void insert(struct ed *e, const char *s, size_t n)
{
	size_t i, len = e->b.len;
	for (i = 0; i < n; i++)
		sb_putc(&e->b, 0);
	memmove(e->b.s + e->pos + n, e->b.s + e->pos, len - e->pos);
	memcpy(e->b.s + e->pos, s, n);
	e->pos += n;
}

static void cut(struct ed *e, size_t from, size_t to)
{
	if (from >= to)
		return;
	memmove(e->b.s + from, e->b.s + to, e->b.len - to);
	e->b.len -= to - from;
	e->b.s[e->b.len] = 0;
	if (e->pos > to)
		e->pos -= to - from;
	else if (e->pos > from)
		e->pos = from;
}

static int killing(int fn)
{
	return fn == E_KILL_LINE || fn == E_KILL_WORD || fn == E_KILL_ALL || fn == E_DISCARD || fn == E_RUBOUT ||
	       fn == E_BACK_KILL_WORD || fn == E_BACK_KILL_LINE;
}

static void kill_text(struct ed *e, size_t from, size_t to)
{
	struct sbuf b = { 0 };
	if (from >= to)
		return;
	if (killing(e->last) && killed && from < e->pos)
		sb_put(&b, e->b.s + from, to - from), sb_puts(&b, killed);
	else if (killing(e->last) && killed)
		sb_puts(&b, killed), sb_put(&b, e->b.s + from, to - from);
	else
		sb_put(&b, e->b.s + from, to - from);
	free(killed);
	killed = sb_take(&b);
	cut(e, from, to);
}

static void load(struct ed *e, const char *s)
{
	e->b.len = 0;
	sb_puts(&e->b, s);
	e->pos = e->b.len;
}

static size_t before(struct ed *e, size_t p)
{
	if (p)
		p--;
	while (p && (e->b.s[p] & 0xC0) == 0x80)
		p--;
	return p;
}

static size_t after(struct ed *e, size_t p)
{
	if (p < e->b.len)
		p++;
	while (p < e->b.len && (e->b.s[p] & 0xC0) == 0x80)
		p++;
	return p;
}

static int letter(unsigned char c)
{
	return c == '_' || c >= 128 || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
}

static size_t word_left(struct ed *e, size_t p)
{
	while (p && !letter(e->b.s[p - 1]))
		p--;
	while (p && letter(e->b.s[p - 1]))
		p--;
	return p;
}

static size_t word_right(struct ed *e, size_t p)
{
	while (p < e->b.len && !letter(e->b.s[p]))
		p++;
	while (p < e->b.len && letter(e->b.s[p]))
		p++;
	return p;
}

static size_t blank_left(struct ed *e, size_t p)
{
	while (p && strchr(" \t\n", e->b.s[p - 1]))
		p--;
	while (p && !strchr(" \t\n", e->b.s[p - 1]))
		p--;
	return p;
}

static void history_go(struct ed *e, int to)
{
	if (to < 0 || to > history_count()) {
		bell();
		return;
	}
	if (e->hidx == history_count()) {
		free(e->saved);
		e->saved = text_of(e);
	}
	e->hidx = to;
	load(e, to == history_count() ? e->saved ? e->saved : "" : history_entry(to));
	forget();
}

static void history_prefix(struct ed *e, int dir)
{
	size_t pos = e->pos;
	int i;
	for (i = e->hidx + dir; i >= 0 && i < history_count(); i += dir)
		if (!strncmp(history_entry(i), e->b.s ? e->b.s : "", pos) &&
		    (strlen(history_entry(i)) != e->b.len || memcmp(history_entry(i), e->b.s, e->b.len))) {
			history_go(e, i);
			e->pos = pos < e->b.len ? pos : e->b.len;
			return;
		}
	if (dir > 0 && e->saved && e->hidx != history_count()) {
		history_go(e, history_count());
		e->pos = pos < e->b.len ? pos : e->b.len;
		return;
	}
	bell();
}

static int search(struct ed *e)
{
	struct sbuf q = { 0 }, p = { 0 };
	const char *prompt = e->prompt, *hit;
	char *was = text_of(e), ch;
	size_t pos = e->pos;
	int at = e->hidx, i, c, found = 1, again = 0, ret = 0;
	if (e->hidx == history_count()) {
		free(e->saved);
		e->saved = xstrdup(was);
	}
	for (;;) {
		p.len = 0;
		sb_puts(&p, found ? "(search) `" : "(no match) `");
		sb_puts(&p, q.len ? q.s : "");
		sb_puts(&p, "': ");
		e->prompt = p.s;
		draw(e);
		c = key(-1);
		if (c == -2 && resized && !sigint) {
			resized = 0;
			continue;
		}
		if (c < 0 || c == 7) {
			load(e, was);
			e->pos = pos;
			ret = c == 7 ? 0 : c;
			break;
		}
		again = c == 18;
		if (c == 8 || c == 127) {
			while (q.len && (q.s[--q.len] & 0xC0) == 0x80)
				;
			if (q.s)
				q.s[q.len] = 0;
			at = history_count();
		} else if (c >= 32) {
			ch = c;
			sb_putc(&q, ch);
		} else if (c == 19) {
			for (i = at + 1; q.len && i < history_count() && !strstr(history_entry(i), q.s); i++)
				;
			found = q.len && i < history_count();
			if (found) {
				at = i;
				load(e, history_entry(at));
			}
			continue;
		} else if (!again) {
			ch = c;
			if (c != 27 || (i = key(50)) == -3) {
				if (c != 27)
					unread(&ch, 1);
			} else if (i >= 0) {
				char two[2] = { 27, i };
				unread(two, 2);
			}
			if (found && at < history_count())
				e->hidx = at;
			break;
		}
		if (!q.len)
			continue;
		i = at - again;
		if (i >= history_count())
			i = history_count() - 1;
		for (hit = NULL; i >= 0 && !(hit = strstr(history_entry(i), q.s)); i--)
			;
		found = hit != NULL;
		if (hit) {
			at = i;
			load(e, history_entry(i));
			e->pos = hit - history_entry(i);
		}
	}
	e->prompt = prompt;
	free(q.s);
	free(p.s);
	free(was);
	return ret;
}

static int by_name(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static const char *shown(const struct compl *c, int i)
{
	const char *s = c->v.v[i], *b = c->files ? strrchr(s, '/') : NULL;
	return b && b[1] ? b + 1 : s;
}

static int width_of(const char *s)
{
	const char *end = s + strlen(s);
	int w = 0;
	size_t n;
	for (; s < end; s += n)
		w += cell(s, end, &n);
	return w;
}

static void list_matches(struct ed *e, struct compl *c)
{
	struct sbuf o = { 0 };
	char ask[80];
	int width = term_width(), max = 0, cols, rows, i, k, w, ch;
	leave_line(e);
	if (c->v.n > 120) {
		snprintf(ask, sizeof ask, "Show all %d possibilities? (y or n) ", c->v.n);
		write_all(2, ask, strlen(ask));
		do
			ch = key(-1);
		while (ch >= 0 && !strchr("yYnN \177\t\r\n\007", ch));
		write(2, "\r\n", 2);
		if (ch < 0 || !strchr("yY \t", ch) || !ch)
			return;
	}
	for (i = 0; i < c->v.n; i++)
		if ((w = width_of(shown(c, i))) > max)
			max = w;
	max += 2;
	cols = width / max;
	if (cols < 1)
		cols = 1;
	rows = (c->v.n + cols - 1) / cols;
	for (i = 0; i < rows; i++) {
		for (k = i; k < c->v.n; k += rows) {
			const char *s = shown(c, k), *end = s + strlen(s);
			size_t n;
			for (w = 0; s < end; s += n) {
				int cw = cell(s, end, &n);
				if ((unsigned char)*s < 32 || *s == 127) {
					sb_putc(&o, '^');
					sb_putc(&o, *s ^ 64);
				} else {
					sb_put(&o, s, n);
				}
				w += cw;
			}
			while (k + rows < c->v.n && w++ < max)
				sb_putc(&o, ' ');
		}
		sb_puts(&o, "\r\n");
	}
	write_all(2, o.s, o.len);
	free(o.s);
}

static void put_name(struct sbuf *o, const char *s, size_t n, const struct compl *c)
{
	size_t i = 0;
	if (c->raw || !c->files) {
		sb_put(o, s, n);
		return;
	}
	if (c->quote)
		sb_putc(o, c->quote);
	else if (*s == '~')
		sb_putc(o, s[i++]);
	for (; i < n; i++) {
		if (!c->quote && s[i] == '\n') {
			sb_puts(o, "$'\\n'");
			continue;
		}
		if (c->quote == '"' ? strchr("\"\\$`", s[i]) != NULL :
		    !c->quote && strchr(" \t\n|&;()<>\\\"'$`*?[]{}!#~", s[i]) != NULL)
			sb_putc(o, '\\');
		if (c->quote == '\'' && s[i] == '\'')
			sb_puts(o, "'\\'");
		sb_putc(o, s[i]);
	}
}

static int complete(struct ed *e, int list, int menu)
{
	static struct compl kept;
	static int turn;
	static size_t from;
	struct compl c;
	struct sbuf o = { 0 };
	struct stat st;
	size_t lcp, k;
	int i, n, isdir = 0;
	char *real;

	if (menu && e->last == E_MENU && kept.v.n) {
		c = kept;
		turn = (turn + 1) % c.v.n;
		cut(e, from, e->pos);
		put_name(&o, c.v.v[turn], strlen(c.v.v[turn]), &c);
		insert(e, o.s, o.len);
		free(o.s);
		return 0;
	}
	tcsetattr(0, TCSADRAIN, &cooked);
	complete_at(e->b.s ? e->b.s : "", e->b.len, e->pos, &c);
	tcsetattr(0, TCSADRAIN, &raw);
	if (!c.nosort && c.v.n > 1)
		qsort(c.v.v, c.v.n, sizeof *c.v.v, by_name);
	for (i = n = 0; i < c.v.n; i++) {
		if (n && !strcmp(c.v.v[n - 1], c.v.v[i]))
			free(c.v.v[i]);
		else
			c.v.v[n++] = c.v.v[i];
	}
	c.v.n = n;
	if (!n) {
		bell();
		strv_free(&c.v);
		return 0;
	}
	if (menu) {
		strv_free(&kept.v);
		kept = c;
		from = c.start;
		turn = 0;
		cut(e, from, e->pos);
		put_name(&o, c.v.v[0], strlen(c.v.v[0]), &c);
		insert(e, o.s, o.len);
		free(o.s);
		return 0;
	}
	if (list) {
		list_matches(e, &c);
		strv_free(&c.v);
		return 0;
	}
	lcp = strlen(c.v.v[0]);
	for (i = 1; i < n; i++) {
		for (k = 0; k < lcp && (completion_fold ? (c.v.v[i][k] | 32) == (c.v.v[0][k] | 32) : c.v.v[i][k] == c.v.v[0][k]); k++)
			;
		lcp = k;
	}
	while (lcp && (c.v.v[0][lcp] & 0xC0) == 0x80)
		lcp--;
	put_name(&o, c.v.v[0], lcp, &c);
	if (n == 1) {
		if (c.files && SLASH) {
			real = *c.v.v[0] == '~' ? expand_str(c.v.v[0]) : xstrdup(c.v.v[0]);
			isdir = stat(real, &st) == 0 && S_ISDIR(st.st_mode);
			free(real);
		}
		if (isdir) {
			if (c.v.v[0][lcp - 1] != '/')
				sb_putc(&o, '/');
		} else {
			if (c.close)
				sb_putc(&o, c.close);
			if (c.files && c.quote)
				sb_putc(&o, c.quote);
			if (!c.nospace && c.close != '/' && c.close != '}')
				sb_putc(&o, ' ');
		}
	}
	if (o.len < e->pos - c.start && n > 1) {
		o.len = 0;
		sb_put(&o, e->b.s + c.start, e->pos - c.start);
	}
	if (o.len == e->pos - c.start && !memcmp(o.s, e->b.s + c.start, o.len)) {
		if (n > 1 && (SHOW || e->last == E_COMPLETE))
			list_matches(e, &c);
		else
			bell();
	} else {
		cut(e, c.start, e->pos);
		insert(e, o.s, o.len);
	}
	free(o.s);
	strv_free(&c.v);
	return 0;
}

static void change_case(struct ed *e, int fn)
{
	size_t end = word_right(e, e->pos);
	int first = 1;
	for (; e->pos < end; e->pos++) {
		char *c = &e->b.s[e->pos];
		if (!letter(*c))
			continue;
		if ((fn == E_UPCASE || (fn == E_CAPITAL && first)) && *c >= 'a' && *c <= 'z')
			*c -= 32;
		else if ((fn == E_DOWNCASE || (fn == E_CAPITAL && !first)) && *c >= 'A' && *c <= 'Z')
			*c += 32;
		first = 0;
	}
}

static void swap_parts(struct ed *e, size_t a, size_t b, size_t c, size_t d)
{
	struct sbuf o = { 0 };
	sb_put(&o, e->b.s + c, d - c);
	sb_put(&o, e->b.s + b, c - b);
	sb_put(&o, e->b.s + a, b - a);
	memcpy(e->b.s + a, o.s, d - a);
	free(o.s);
	e->pos = d;
}

static void shell_command(struct ed *e, const char *cmd)
{
	char num[24], *copy = xstrdup(cmd);
	const char *v;
	long p;
	int st = status;
	sb_puts(&e->b, "");
	var_set("READLINE_LINE", e->b.s, 0);
	snprintf(num, sizeof num, "%lu", (unsigned long)e->pos);
	var_set("READLINE_POINT", num, 0);
	snprintf(num, sizeof num, "\r\033[%dA\033[J", e->row);
	write_all(2, e->row ? num : "\r\033[J", strlen(e->row ? num : "\r\033[J"));
	e->row = 0;
	tcsetattr(0, TCSADRAIN, &cooked);
	run_source(copy, NULL);
	tcsetattr(0, TCSADRAIN, &raw);
	free(copy);
	status = st;
	v = var_get("READLINE_LINE");
	if (v)
		load(e, v);
	v = var_get("READLINE_POINT");
	p = v ? atol(v) : 0;
	e->pos = p < 0 ? 0 : (size_t)p > e->b.len ? e->b.len : (size_t)p;
	while (e->pos < e->b.len && e->pos && (e->b.s[e->pos] & 0xC0) == 0x80)
		e->pos--;
	var_unset("READLINE_LINE");
	var_unset("READLINE_POINT");
}

static void paste(struct ed *e)
{
	struct sbuf b = { 0 };
	int c;
	while ((c = key(2000)) >= 0) {
		sb_putc(&b, c == '\r' ? '\n' : c);
		if (b.len >= 6 && !memcmp(b.s + b.len - 6, "\033[201~", 6)) {
			b.len -= 6;
			break;
		}
	}
	if (b.len)
		insert(e, b.s, b.len);
	free(b.s);
}

static int pending_bytes(void)
{
	struct pollfd pf = { 0, POLLIN, 0 };
	return poll(&pf, 1, 0) > 0;
}

static int read_command(struct ed *e, char *seq, int *len, const char **text)
{
	int c, i, hit, longer, best = -1, bestlen = 0;
	*len = 0;
	for (;;) {
		c = key(*len ? (seq[0] == 27 && *len == 1 ? 100 : 600) : -1);
		if (c == -3) {
			if (best < 0) {
				*len = 0;
				continue;
			}
			break;
		}
		if (c < 0) {
			if (c == -2 && resized && !sigint && !*len) {
				resized = 0;
				draw(e);
				continue;
			}
			return c;
		}
		seq[(*len)++] = c;
		for (i = longer = 0, hit = -1; i < nbinds; i++) {
			if (binds[i].len < *len || memcmp(binds[i].seq, seq, *len))
				continue;
			if (binds[i].len == *len)
				hit = i;
			else
				longer = 1;
		}
		if (hit >= 0) {
			best = hit;
			bestlen = *len;
		}
		if (longer && *len < SEQ_MAX)
			continue;
		if (hit < 0 && *len > 2 && seq[0] == 27 && (seq[1] == '[' || seq[1] == 'O')) {
			while (*len < SEQ_MAX && !(c >= '@' && c <= '~') && (c = key(100)) >= 0)
				;
			*len = 0;
			best = -1;
			continue;
		}
		break;
	}
	if (best >= 0) {
		if (*len > bestlen)
			unread(seq + bestlen, *len - bestlen);
		*len = bestlen;
		*text = binds[best].text;
		return binds[best].fn;
	}
	if (*len > 1) {
		if (seq[0] != 27)
			unread(seq + 1, *len - 1);
		*len = 1;
	}
	return (unsigned char)seq[0] >= 32 ? E_SELF : E_NONE;
}

static int run(struct ed *e, int fn, const char *seq, int len, const char *text)
{
	size_t a, b;
	char *s, *out;
	int c, i;
	switch (fn) {
	case E_ABORT:
		forget();
		load(e, "");
		e->hidx = history_count();
		bell();
		break;
	case E_ACCEPT: return 1;
	case E_BACK_CHAR: e->pos = before(e, e->pos); break;
	case E_CHAR: e->pos = after(e, e->pos); break;
	case E_BACK_WORD: e->pos = word_left(e, e->pos); break;
	case E_WORD: e->pos = word_right(e, e->pos); break;
	case E_LINE_START: e->pos = 0; break;
	case E_LINE_END: e->pos = e->b.len; break;
	case E_BACK_DEL: cut(e, before(e, e->pos), e->pos); break;
	case E_EOF:
	case E_DELETE: cut(e, e->pos, after(e, e->pos)); break;
	case E_DISCARD:
	case E_BACK_KILL_LINE: kill_text(e, 0, e->pos); break;
	case E_KILL_LINE: kill_text(e, e->pos, e->b.len); break;
	case E_KILL_ALL: kill_text(e, 0, e->b.len); break;
	case E_KILL_WORD: kill_text(e, e->pos, word_right(e, e->pos)); break;
	case E_BACK_KILL_WORD: kill_text(e, word_left(e, e->pos), e->pos); break;
	case E_RUBOUT: kill_text(e, blank_left(e, e->pos), e->pos); break;
	case E_DEL_SPACE:
		for (a = e->pos; a && strchr(" \t", e->b.s[a - 1]); a--)
			;
		for (b = e->pos; b < e->b.len && strchr(" \t", e->b.s[b]); b++)
			;
		cut(e, a, b);
		break;
	case E_YANK:
		if (killed)
			insert(e, killed, strlen(killed));
		break;
	case E_YANK_ARG:
		i = e->last == E_YANK_ARG ? e->arg_at - 1 : history_count() - 1;
		if (i < 0) {
			bell();
			break;
		}
		if (e->last == E_YANK_ARG)
			cut(e, e->arg_from, e->pos);
		s = history_last_word(i);
		e->arg_at = i;
		e->arg_from = e->pos;
		insert(e, s, strlen(s));
		free(s);
		break;
	case E_HIST_FIRST: history_go(e, 0); break;
	case E_HIST_LAST: history_go(e, history_count()); break;
	case E_PREV: history_go(e, e->hidx - 1); break;
	case E_NEXT: history_go(e, e->hidx + 1); break;
	case E_SEARCH_BACK: history_prefix(e, -1); break;
	case E_SEARCH_FORW: history_prefix(e, 1); break;
	case E_ISEARCH: return search(e);
	case E_CLEAR:
		write(2, "\033[H\033[2J", 7);
		e->row = 0;
		break;
	case E_REDRAW: break;
	case E_COMPLETE: return complete(e, 0, 0);
	case E_LIST: return complete(e, 1, 0);
	case E_MENU: return complete(e, 0, 1);
	case E_CAPITAL:
	case E_DOWNCASE:
	case E_UPCASE: change_case(e, fn); break;
	case E_SWAP:
		b = e->pos == e->b.len ? e->pos : after(e, e->pos);
		a = before(e, b);
		if (a)
			swap_parts(e, before(e, a), a, a, b);
		else
			bell();
		break;
	case E_SWAP_WORDS: {
		size_t d = word_right(e, e->pos), x = word_left(e, d), y = word_left(e, x), z = word_right(e, y);
		if (y < x && z <= x && d > x)
			swap_parts(e, y, z, x, d);
		else
			bell();
		break;
	}
	case E_COMMENT:
		e->pos = 0;
		insert(e, "#", 1);
		return 1;
	case E_HIST_EXPAND:
		s = text_of(e);
		if (history_expand(s, &out) >= 0) {
			load(e, out);
			free(out);
		} else {
			e->row = 0;
		}
		free(s);
		break;
	case E_REVERT:
	case E_UNDO:
		while (nundo > 0) {
			s = undo[--nundo].text;
			i = strlen(s) != e->b.len || (e->b.len && memcmp(s, e->b.s, e->b.len));
			if (i) {
				load(e, s);
				e->pos = undo[nundo].pos;
			}
			free(s);
			if (i && fn == E_UNDO)
				break;
		}
		break;
	case E_QUOTED:
		c = key(-1);
		if (c >= 0) {
			char ch = c;
			insert(e, &ch, 1);
		}
		break;
	case E_PASTE: paste(e); break;
	case E_EDIT:
		leave_line(e);
		s = text_of(e);
		tcsetattr(0, TCSADRAIN, &cooked);
		out = history_edit(NULL, s);
		tcsetattr(0, TCSADRAIN, &raw);
		free(s);
		if (!out)
			break;
		load(e, out);
		free(out);
		while (e->b.len && e->b.s[e->b.len - 1] == '\n')
			e->b.s[--e->b.len] = 0;
		e->pos = e->b.len;
		draw(e);
		return 1;
	case E_MACRO:
		if (++macros > 16)
			bell();
		else
			unread(text, strlen(text));
		break;
	case E_SHELL: shell_command(e, text); break;
	case E_SELF:
		(void)len;
		insert(e, seq, 1);
		break;
	}
	return 0;
}

static int changes(int fn)
{
	return killing(fn) || fn == E_YANK || fn == E_YANK_ARG || fn == E_COMPLETE || fn == E_MENU || fn == E_CAPITAL ||
	       fn == E_DOWNCASE || fn == E_UPCASE || fn == E_SWAP || fn == E_SWAP_WORDS || fn == E_PASTE ||
	       fn == E_QUOTED || fn == E_BACK_DEL || fn == E_DELETE || fn == E_DEL_SPACE || fn == E_SELF ||
	       fn == E_HIST_EXPAND || fn == E_SHELL;
}

int edit_line(const char *prompt, struct sbuf *line)
{
	struct ed e;
	struct sigaction sa, old;
	char seq[SEQ_MAX + 1], *doomed = NULL;
	const char *text = NULL;
	int ret = 0, fn, len, paste_on;

	if (tcgetattr(0, &cooked) < 0)
		return -3;
	prepare();
	memset(&e, 0, sizeof e);
	e.prompt = prompt;
	e.hidx = history_count();
	e.last = -1;
	sb_puts(&e.b, line->len ? line->s : "");
	e.pos = e.b.len;
	raw = cooked;
	raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
	raw.c_iflag &= ~(ICRNL | IXON);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	raw.c_cc[VQUIT] = 0;
	raw.c_cc[VSUSP] = 0;
	tcsetattr(0, TCSADRAIN, &raw);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_resize;
	sigaction(SIGWINCH, &sa, &old);
	resized = 0;
	sigint = 0;
	forget();
	paste_on = PASTE && var_get("TERM") && strcmp(var_get("TERM"), "dumb") && strcmp(var_get("TERM"), "linux");
	if (paste_on)
		write(2, "\033[?2004h", 8);
	draw(&e);
	while (!ret) {
		fn = sigint ? -2 : read_command(&e, seq, &len, &text);
		if (fn == -2 && !sigint)
			continue;
		if (fn == -2 || sigint) {
			e.pos = e.b.len;
			draw(&e);
			write(2, "^C\r\n", 4);
			ret = -1;
			break;
		}
		if (fn == -1 || (fn == E_EOF && !e.b.len) || (fn == E_DELETE && !e.b.len && seq[0] == 4)) {
			write(2, "\r\n", 2);
			ret = -4;
			break;
		}
		if (changes(fn) && !(fn == E_SELF && e.last == E_SELF))
			remember(&e);
		if (fn == E_SHELL)
			text = doomed = xstrdup(text);
		if (fn == E_SELF && e.pos == e.b.len && (unsigned char)seq[0] >= 32 && seq[0] != 127 &&
		    !(seq[0] & 0x80) && e.col + 1 < term_width() && qpos >= queue.len && e.row == e.rowend) {
			insert(&e, seq, 1);
			write(2, seq, 1);
			e.col++;
			e.last = fn;
			continue;
		}
		ret = run(&e, fn, seq, len, text);
		free(doomed);
		doomed = NULL;
		e.last = fn;
		if (ret == -1)
			ret = -4;
		else if (ret == -2)
			ret = 0;
		if (!ret && !(fn == E_SELF && (qpos < queue.len || pending_bytes())))
			draw(&e);
	}
	if (ret == 1)
		leave_line(&e);
	if (paste_on)
		write(2, "\033[?2004l", 8);
	sigaction(SIGWINCH, &old, NULL);
	tcsetattr(0, TCSADRAIN, &cooked);
	sigint = 0;
	line->len = 0;
	sb_put(line, e.b.s ? e.b.s : "", e.b.len);
	free(e.b.s);
	free(e.saved);
	return ret == -4 ? 0 : ret;
}
