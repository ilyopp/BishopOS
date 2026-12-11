#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include "bsh.h"

#define HIST_MAX 500
#define COMP_MAX 512

enum { K_NONE = -3, K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL };

struct ed {
	char *buf;
	size_t cap;
	size_t len;
	size_t pos;
	const char *prompt;
};

static struct termios raw;
static char *hist[HIST_MAX];
static int hstart, hcount;

static char cpool[32768];
static char *cands[COMP_MAX];
static int ncands;
static size_t cused;

static char *hentry(int k)
{
	return hist[(hstart + k) % HIST_MAX];
}

void history_add(const char *line)
{
	size_t n = strlen(line);
	while (n && line[n - 1] == '\n')
		n--;
	if (!n || (hcount && strlen(hentry(hcount - 1)) == n && !strncmp(hentry(hcount - 1), line, n)))
		return;
	if (hcount == HIST_MAX) {
		free(hist[hstart]);
		hist[hstart] = xstrndup(line, n);
		hstart = (hstart + 1) % HIST_MAX;
		return;
	}
	hist[(hstart + hcount++) % HIST_MAX] = xstrndup(line, n);
}

int history_count(void)
{
	return hcount;
}

const char *history_entry(int i)
{
	return hentry(i);
}

void history_clear(void)
{
	int i;
	for (i = 0; i < hcount; i++)
		free(hentry(i));
	hcount = hstart = 0;
}

static char *history_path(void)
{
	const char *f = var_get("HISTFILE"), *home = var_get("HOME");
	struct sbuf b = { 0 };
	if (f)
		return *f ? xstrdup(f) : NULL;
	if (!home)
		return NULL;
	sb_puts(&b, home);
	sb_puts(&b, "/.bsh_history");
	return sb_take(&b);
}

void history_load(void)
{
	char *path = history_path(), *text, *p, *nl;
	if (!path)
		return;
	if (read_file(path, &text) == 0) {
		for (p = text; *p; p = nl + 1) {
			nl = strchr(p, '\n');
			if (!nl) {
				history_add(p);
				break;
			}
			*nl = 0;
			history_add(p);
		}
		free(text);
	}
	free(path);
}

void history_save(void)
{
	char *path = history_path();
	struct sbuf b = { 0 };
	int i, fd;
	if (!path)
		return;
	for (i = 0; i < hcount; i++) {
		if (strchr(hentry(i), '\n'))
			continue;
		sb_puts(&b, hentry(i));
		sb_putc(&b, '\n');
	}
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd >= 0) {
		if (b.len)
			write_all(fd, b.s, b.len);
		close(fd);
	}
	free(b.s);
	free(path);
}

static int key(void)
{
	unsigned char c;
	ssize_t r = read(0, &c, 1);
	if (r < 0 && errno == EINTR)
		return -2;
	if (r <= 0)
		return -1;
	return c;
}

static int key_timeout(void)
{
	struct termios t = raw;
	int c;
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 1;
	tcsetattr(0, TCSANOW, &t);
	c = key();
	tcsetattr(0, TCSANOW, &raw);
	return c;
}

static int escape(void)
{
	int a = key_timeout(), b, t;
	if (a != '[' && a != 'O')
		return K_NONE;
	b = key();
	switch (b) {
	case 'A': return K_UP;
	case 'B': return K_DOWN;
	case 'C': return K_RIGHT;
	case 'D': return K_LEFT;
	case 'H': return K_HOME;
	case 'F': return K_END;
	}
	if (b < '0' || b > '9')
		return K_NONE;
	do
		t = key();
	while (t >= 0 && t != '~' && !((t >= 'A' && t <= 'Z') || (t >= 'a' && t <= 'z')));
	if (t != '~')
		return K_NONE;
	if (b == '1' || b == '7')
		return K_HOME;
	if (b == '4' || b == '8')
		return K_END;
	if (b == '3')
		return K_DEL;
	return K_NONE;
}

static void refresh(struct ed *e)
{
	dprintf(2, "\r%s", e->prompt);
	write(2, e->buf, e->len);
	write(2, "\033[K", 3);
	if (e->len > e->pos)
		dprintf(2, "\033[%luD", (unsigned long)(e->len - e->pos));
}

static void insert(struct ed *e, const char *s, size_t n)
{
	if (e->len + n + 1 > e->cap)
		return;
	memmove(e->buf + e->pos + n, e->buf + e->pos, e->len - e->pos);
	memcpy(e->buf + e->pos, s, n);
	e->len += n;
	e->pos += n;
}

static void erase(struct ed *e, size_t from, size_t to)
{
	memmove(e->buf + from, e->buf + to, e->len - to);
	e->len -= to - from;
	if (e->pos > to)
		e->pos -= to - from;
	else if (e->pos > from)
		e->pos = from;
}

static void load(struct ed *e, const char *s)
{
	size_t n = strlen(s);
	if (n >= e->cap)
		n = e->cap - 1;
	memcpy(e->buf, s, n);
	e->len = e->pos = n;
}

static void cand_add(const char *s)
{
	size_t len = strlen(s) + 1;
	int i;
	for (i = 0; i < ncands; i++)
		if (!strcmp(cands[i], s))
			return;
	if (ncands == COMP_MAX || cused + len > sizeof cpool)
		return;
	cands[ncands++] = memcpy(cpool + cused, s, len);
	cused += len;
}

static void scan_dir(const char *dir, const char *prefix, size_t plen)
{
	struct dirent *e;
	DIR *d = opendir(dir);
	if (!d)
		return;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (e->d_name[0] == '.' && (plen == 0 || prefix[0] != '.'))
			continue;
		if (!strncmp(e->d_name, prefix, plen))
			cand_add(e->d_name);
	}
	closedir(d);
}

static void complete_commands(const char *prefix, size_t plen)
{
	char dir[4096];
	const char *p = var_get("PATH"), *end, *name;
	size_t len;
	int i;

	for (i = 0; (name = builtin_name(i)); i++)
		if (!strncmp(name, prefix, plen))
			cand_add(name);
	if (!p)
		p = "/bin";
	for (;;) {
		end = strchr(p, ':');
		len = end ? (size_t)(end - p) : strlen(p);
		if (len && len < sizeof dir) {
			memcpy(dir, p, len);
			dir[len] = 0;
			scan_dir(dir, prefix, plen);
		}
		if (!end)
			break;
		p = end + 1;
	}
}

static void sort_cands(void)
{
	int i, j;
	char *t;
	for (i = 1; i < ncands; i++) {
		t = cands[i];
		for (j = i; j > 0 && strcmp(cands[j - 1], t) > 0; j--)
			cands[j] = cands[j - 1];
		cands[j] = t;
	}
}

static void list_cands(void)
{
	struct winsize ws;
	int width = 80, max = 0, cols, i, len;

	sort_cands();
	if (ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_col)
		width = ws.ws_col;
	for (i = 0; i < ncands; i++) {
		len = strlen(cands[i]);
		if (len > max)
			max = len;
	}
	cols = width / (max + 2);
	if (cols < 1)
		cols = 1;
	write(2, "\n", 1);
	for (i = 0; i < ncands; i++) {
		if (i % cols == cols - 1 || i == ncands - 1)
			dprintf(2, "%s\n", cands[i]);
		else
			dprintf(2, "%-*s", max + 2, cands[i]);
	}
}

static void complete(struct ed *e)
{
	char word[LINE_MAX], dir[LINE_MAX], full[LINE_MAX * 2];
	const char *base;
	size_t start = e->pos, i, blen, lcp;
	struct stat st;
	int cmdpos, files;

	while (start > 0 && !strchr(" \t|&;<>", e->buf[start - 1]))
		start--;
	for (i = start; i > 0 && (e->buf[i - 1] == ' ' || e->buf[i - 1] == '\t'); i--)
		;
	cmdpos = i == 0 || strchr("|&;", e->buf[i - 1]);
	memcpy(word, e->buf + start, e->pos - start);
	word[e->pos - start] = 0;

	ncands = 0;
	cused = 0;
	files = !cmdpos || strchr(word, '/');
	if (files) {
		base = strrchr(word, '/');
		if (base) {
			base++;
			memcpy(dir, word, base - word);
			dir[base - word] = 0;
		} else {
			base = word;
			strcpy(dir, ".");
		}
		blen = strlen(base);
		scan_dir(dir, base, blen);
	} else {
		base = word;
		blen = strlen(word);
		complete_commands(word, blen);
	}
	if (ncands == 0) {
		write(2, "\a", 1);
		return;
	}
	lcp = strlen(cands[0]);
	for (i = 1; i < (size_t)ncands; i++) {
		size_t k = 0;
		while (k < lcp && cands[i][k] == cands[0][k])
			k++;
		lcp = k;
	}
	if (lcp > blen)
		insert(e, cands[0] + blen, lcp - blen);
	if (ncands == 1) {
		snprintf(full, sizeof full, "%s%s", base == word ? "" : dir, cands[0]);
		if (files && stat(full, &st) == 0 && S_ISDIR(st.st_mode))
			insert(e, "/", 1);
		else
			insert(e, " ", 1);
	} else if (lcp == blen) {
		list_cands();
	}
}

int edit_line(const char *prompt, char *line, size_t cap)
{
	static char saved[LINE_MAX];
	struct termios old;
	struct ed e = { line, cap, 0, 0, prompt };
	int hidx = hcount, c, ret;

	if (tcgetattr(0, &old) < 0)
		return -3;
	raw = old;
	raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
	raw.c_iflag &= ~(ICRNL | IXON);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	tcsetattr(0, TCSADRAIN, &raw);
	sigint = 0;
	refresh(&e);
	for (;;) {
		c = sigint ? -2 : key();
		if (c == 27)
			c = escape();
		if (c == -2 || sigint) {
			sigint = 0;
			write(2, "^C\n", 3);
			ret = -1;
			break;
		}
		if (c == -1 || (c == 4 && e.len == 0)) {
			write(2, "\n", 1);
			ret = 0;
			break;
		}
		if (c == '\r' || c == '\n') {
			write(2, "\n", 1);
			ret = 1;
			break;
		}
		switch (c) {
		case 1:
		case K_HOME:
			e.pos = 0;
			break;
		case 5:
		case K_END:
			e.pos = e.len;
			break;
		case 2:
		case K_LEFT:
			if (e.pos > 0)
				e.pos--;
			break;
		case 6:
		case K_RIGHT:
			if (e.pos < e.len)
				e.pos++;
			break;
		case 8:
		case 127:
			if (e.pos > 0)
				erase(&e, e.pos - 1, e.pos);
			break;
		case 4:
		case K_DEL:
			if (e.pos < e.len)
				erase(&e, e.pos, e.pos + 1);
			break;
		case 11:
			e.len = e.pos;
			break;
		case 21:
			erase(&e, 0, e.pos);
			break;
		case 23: {
			size_t q = e.pos;
			while (q > 0 && e.buf[q - 1] == ' ')
				q--;
			while (q > 0 && e.buf[q - 1] != ' ')
				q--;
			erase(&e, q, e.pos);
			break;
		}
		case 12:
			write(2, "\033[H\033[2J", 7);
			break;
		case 16:
		case K_UP:
			if (hidx > 0) {
				if (hidx == hcount) {
					memcpy(saved, e.buf, e.len);
					saved[e.len] = 0;
				}
				load(&e, hentry(--hidx));
			}
			break;
		case 14:
		case K_DOWN:
			if (hidx < hcount) {
				hidx++;
				load(&e, hidx == hcount ? saved : hentry(hidx));
			}
			break;
		case 9:
			e.buf[e.len] = 0;
			complete(&e);
			break;
		default:
			if (c >= 32 && c < 256 && c != 127) {
				char ch = c;
				insert(&e, &ch, 1);
			}
		}
		refresh(&e);
	}
	tcsetattr(0, TCSADRAIN, &old);
	line[e.len] = 0;
	return ret;
}
