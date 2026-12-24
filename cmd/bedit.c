#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <signal.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

#define TAB      8
#define UNDO_OPS 200000
#define UNDO_BYTES (32 << 20)
#define PATH_LEN 4096
#define ctrl(k)  ((k) & 0x1f)

enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_PGUP, K_PGDN, K_DEL };

struct line {
	char *s;
	int len;
	int cap;
};

struct buf {
	char *b;
	size_t len;
	size_t cap;
};

struct op {
	char *s;
	int kind, y, x, len, group, cy, cx, ey, ex;
};

enum { LINE_IN, LINE_OUT, TEXT_IN, TEXT_OUT };

static struct line *lines;
static int nlines, lcap;
static struct op *ops;
static int nops, opcap, pos, saved, group, logging;
static size_t opbytes;
static struct line *cutbuf;
static int ncut, cutcap, cutting;
static int cy, cx, want = -1;
static int rowoff, coloff, rows = 24, cols = 80;
static int modified, raw_on, typed, ty, tx;
static volatile sig_atomic_t resized;
static char filename[PATH_LEN];
static char msg[256];
static char query[256];
static const char *pr_label;
static const char *pr_text;
static struct termios orig, raw;

static void restore_term(void)
{
	if (raw_on) {
		write(1, "\033[2J\033[H\033[?1049l", 15);
		tcsetattr(0, TCSAFLUSH, &orig);
		raw_on = 0;
	}
}

static void die(const char *what)
{
	int e = errno;
	restore_term();
	dprintf(2, "bedit: %s: %s\n", what, strerror(e));
	exit(1);
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n);
	if (!p)
		die("memory");
	return p;
}

static void reserve(struct line *l, int n)
{
	if (n + 1 > l->cap) {
		l->cap = (n + 1) * 2;
		l->s = xrealloc(l->s, l->cap);
	}
}

static void forget(int from, int to)
{
	int i;
	for (i = from; i < to; i++) {
		opbytes -= ops[i].len;
		free(ops[i].s);
	}
	memmove(&ops[from], &ops[to], (nops - to) * sizeof *ops);
	nops -= to - from;
}

static void record(int kind, int y, int x, const char *text, int len)
{
	struct op *o;
	int cut;
	if (!logging)
		return;
	if (pos < nops) {
		forget(pos, nops);
		if (saved > pos)
			saved = -1;
	}
	if (opbytes > UNDO_BYTES || nops > UNDO_OPS) {
		for (cut = nops / 2; cut < nops && ops[cut].group == ops[cut - 1].group; cut++)
			;
		forget(0, cut);
		saved = saved < cut ? -1 : saved - cut;
	}
	if (nops == opcap) {
		opcap = opcap ? opcap * 2 : 256;
		ops = xrealloc(ops, opcap * sizeof *ops);
	}
	o = &ops[nops++];
	o->s = xrealloc(NULL, len + 1);
	memcpy(o->s, text, len);
	o->s[len] = 0;
	o->kind = kind;
	o->y = y;
	o->x = x;
	o->len = len;
	o->group = group;
	o->cy = o->ey = cy;
	o->cx = o->ex = cx;
	opbytes += len;
	pos = nops;
}

static void line_insert(int at, const char *s, int len)
{
	struct line *l;
	record(LINE_IN, at, 0, s, len);
	if (nlines == lcap) {
		lcap = lcap ? lcap * 2 : 64;
		lines = xrealloc(lines, lcap * sizeof *lines);
	}
	memmove(&lines[at + 1], &lines[at], (nlines - at) * sizeof *lines);
	l = &lines[at];
	l->s = NULL;
	l->len = l->cap = 0;
	reserve(l, len);
	memcpy(l->s, s, len);
	l->s[len] = 0;
	l->len = len;
	nlines++;
}

static void line_delete(int at)
{
	record(LINE_OUT, at, 0, lines[at].s, lines[at].len);
	free(lines[at].s);
	memmove(&lines[at], &lines[at + 1], (nlines - at - 1) * sizeof *lines);
	nlines--;
}

static void text_insert(struct line *l, int at, const char *s, int n)
{
	record(TEXT_IN, l - lines, at, s, n);
	reserve(l, l->len + n);
	memmove(l->s + at + n, l->s + at, l->len - at + 1);
	memcpy(l->s + at, s, n);
	l->len += n;
}

static void text_delete(struct line *l, int at, int n)
{
	record(TEXT_OUT, l - lines, at, l->s + at, n);
	memmove(l->s + at, l->s + at + n, l->len - at - n + 1);
	l->len -= n;
}

static void apply(const struct op *o, int forward)
{
	int in = (o->kind == LINE_IN || o->kind == TEXT_IN) == forward;
	if (o->kind == LINE_IN || o->kind == LINE_OUT) {
		if (in)
			line_insert(o->y, o->s, o->len);
		else
			line_delete(o->y);
	} else if (in)
		text_insert(&lines[o->y], o->x, o->s, o->len);
	else
		text_delete(&lines[o->y], o->x, o->len);
}

static void undo(void)
{
	int g;
	if (!pos) {
		snprintf(msg, sizeof msg, "Nothing to undo");
		return;
	}
	logging = 0;
	for (g = ops[pos - 1].group; pos && ops[pos - 1].group == g;)
		apply(&ops[--pos], 0);
	logging = 1;
	cy = ops[pos].cy;
	cx = ops[pos].cx;
	modified = pos != saved;
}

static void redo(void)
{
	int g;
	if (pos == nops) {
		snprintf(msg, sizeof msg, "Nothing to redo");
		return;
	}
	logging = 0;
	for (g = ops[pos].group; pos < nops && ops[pos].group == g;)
		apply(&ops[pos++], 1);
	logging = 1;
	cy = ops[pos - 1].ey;
	cx = ops[pos - 1].ex;
	modified = pos != saved;
}

static int cont(char c)
{
	return ((unsigned char)c & 0xc0) == 0x80;
}

static int prev_char(struct line *l, int x)
{
	if (x > 0)
		x--;
	while (x > 0 && cont(l->s[x]))
		x--;
	return x;
}

static int next_char(struct line *l, int x)
{
	if (x < l->len)
		x++;
	while (x < l->len && cont(l->s[x]))
		x++;
	return x;
}

static int width_at(char c, int rx)
{
	if (c == '\t')
		return TAB - rx % TAB;
	return cont(c) ? 0 : 1;
}

static int rx_of(struct line *l, int x)
{
	int rx = 0, i;
	for (i = 0; i < x; i++)
		rx += width_at(l->s[i], rx);
	return rx;
}

static int x_of(struct line *l, int target)
{
	int rx = 0, i, w;
	for (i = 0; i < l->len; i++) {
		w = width_at(l->s[i], rx);
		if (w && rx + w > target)
			break;
		rx += w;
	}
	return i;
}

static void put(struct buf *b, const char *s, size_t n)
{
	if (b->len + n > b->cap) {
		b->cap = (b->len + n) * 2;
		b->b = xrealloc(b->b, b->cap);
	}
	memcpy(b->b + b->len, s, n);
	b->len += n;
}

static void puts_(struct buf *b, const char *s)
{
	put(b, s, strlen(s));
}

static void pad(struct buf *b, int n)
{
	while (n-- > 0)
		put(b, " ", 1);
}

static int text_rows(void)
{
	return rows - 4;
}

static int count_lines(void)
{
	return lines[nlines - 1].len ? nlines : nlines - 1;
}

static void load(void)
{
	struct stat st;
	char *data = NULL;
	size_t got = 0, cap = 0, start, i;
	ssize_t n;
	int fd = open(filename, O_RDONLY);

	if (fd < 0) {
		if (errno != ENOENT)
			die(filename);
		line_insert(0, "", 0);
		snprintf(msg, sizeof msg, "New File");
		return;
	}
	if (fstat(fd, &st) < 0)
		die(filename);
	if (S_ISDIR(st.st_mode)) {
		errno = EISDIR;
		die(filename);
	}
	for (;;) {
		if (got == cap) {
			cap = cap ? cap * 2 : (size_t)st.st_size + 4096;
			data = xrealloc(data, cap);
		}
		n = read(fd, data + got, cap - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			die(filename);
		if (n == 0)
			break;
		got += n;
	}
	close(fd);
	for (start = i = 0; i < got; i++) {
		if (data[i] == '\n') {
			line_insert(nlines, data + start, i - start);
			start = i + 1;
		}
	}
	line_insert(nlines, data + start, got - start);
	free(data);
	snprintf(msg, sizeof msg, "Read %d line%s", count_lines(), count_lines() == 1 ? "" : "s");
}

static int write_all(int fd, const char *s, size_t n)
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

static int save(void)
{
	char tmp[PATH_LEN + 16];
	struct buf out = { 0 };
	struct stat st;
	mode_t mode = 0644;
	int fd, i, direct = 0, exists = 0, e, count = count_lines();

	if (lstat(filename, &st) == 0) {
		exists = 1;
		mode = st.st_mode & 07777;
		direct = !S_ISREG(st.st_mode) || st.st_nlink > 1;
	}
	tmp[0] = 0;
	if (direct) {
		fd = open(filename, O_WRONLY | O_TRUNC);
	} else {
		snprintf(tmp, sizeof tmp, "%s.bedit-tmp", filename);
		fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd < 0)
			tmp[0] = 0;
	}
	if (fd < 0)
		goto fail;
	for (i = 0; i < nlines; i++) {
		put(&out, lines[i].s, lines[i].len);
		if (i < nlines - 1 || lines[i].len)
			put(&out, "\n", 1);
		if (out.len >= 65536 || i == nlines - 1) {
			if (write_all(fd, out.b, out.len) < 0)
				goto fail_close;
			out.len = 0;
		}
	}
	if (!direct && exists)
		fchown(fd, st.st_uid, st.st_gid);
	if ((!direct && fchmod(fd, mode) < 0) || fsync(fd) < 0)
		goto fail_close;
	if (close(fd) < 0)
		goto fail;
	if (!direct && rename(tmp, filename) < 0)
		goto fail;
	free(out.b);
	modified = 0;
	saved = pos;
	typed = 0;
	snprintf(msg, sizeof msg, "Wrote %d line%s", count, count == 1 ? "" : "s");
	return 0;
fail_close:
	e = errno;
	close(fd);
	errno = e;
fail:
	e = errno;
	if (tmp[0])
		unlink(tmp);
	free(out.b);
	snprintf(msg, sizeof msg, "Error writing %s: %s", filename, strerror(e));
	return -1;
}

static void scroll(void)
{
	int rx = rx_of(&lines[cy], cx);
	if (cy < rowoff)
		rowoff = cy;
	if (cy >= rowoff + text_rows())
		rowoff = cy - text_rows() + 1;
	if (rx < coloff)
		coloff = rx;
	if (rx >= coloff + cols)
		coloff = rx - cols + 1;
}

static void draw_line(struct buf *b, struct line *l)
{
	int rx = 0, i, j, w, show = 0;
	char c;
	for (i = 0; i < l->len && rx < coloff + cols; i++) {
		c = l->s[i];
		if (cont(c)) {
			if (show)
				put(b, &c, 1);
			continue;
		}
		w = width_at(c, rx);
		show = rx >= coloff;
		if (c == '\t') {
			for (j = rx; j < rx + w; j++)
				if (j >= coloff && j < coloff + cols)
					put(b, " ", 1);
		} else if (show) {
			if ((unsigned char)c < 32 || c == 127)
				puts_(b, "\033[7m?\033[0m");
			else
				put(b, &c, 1);
		}
		rx += w;
	}
}

static void draw_bar(struct buf *b, const char *left, const char *center, const char *right)
{
	int ll = strlen(left), lc = strlen(center), lr = strlen(right), pos;
	puts_(b, "\033[7m");
	if (ll + lc + lr + 2 > cols) {
		put(b, center, lc < cols ? lc : cols);
		pad(b, cols - lc);
	} else {
		puts_(b, left);
		pos = (cols - lc) / 2;
		if (pos < ll + 1)
			pos = ll + 1;
		pad(b, pos - ll);
		puts_(b, center);
		pad(b, cols - pos - lc - lr);
		puts_(b, right);
	}
	puts_(b, "\033[0m");
}

static void draw_help(struct buf *b, const char *const *items)
{
	int slot = cols / 6, i, len;
	for (i = 0; i < 6 && slot >= 4; i++) {
		len = strlen(items[i * 2 + 1]);
		puts_(b, "\033[7m");
		puts_(b, items[i * 2]);
		puts_(b, "\033[0m ");
		if (len > slot - 4)
			len = slot - 4 > 0 ? slot - 4 : 0;
		put(b, items[i * 2 + 1], len);
		pad(b, slot - 3 - len);
	}
	puts_(b, "\033[K");
}

static void measure(void)
{
	struct winsize ws;
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row && ws.ws_col) {
		rows = ws.ws_row;
		cols = ws.ws_col;
	}
	if (rows < 6)
		rows = 6;
	if (cols < 20)
		cols = 20;
}

static void draw(void)
{
	static const char *const help1[] = {
		"^G", "Help", "^O", "Save", "^W", "Search",
		"^K", "Cut", "^C", "Info", "^_", "To line",
	};
	static const char *const help2[] = {
		"^X", "Exit", "^U", "Paste", "^Y", "Page up",
		"^V", "Page dn", "^Z", "Undo", "^R", "Redo",
	};
	struct buf b = { 0 };
	char title[PATH_LEN + 16], pos[32];
	int y, i, len, crow, ccol;

	measure();
	scroll();
	puts_(&b, "\033[?25l\033[H");
	snprintf(title, sizeof title, "File: %s", filename[0] ? filename : "New Buffer");
	draw_bar(&b, "  bedit", title, modified ? "Modified  " : "");
	puts_(&b, "\r\n");
	for (y = 0; y < text_rows(); y++) {
		i = rowoff + y;
		if (i < nlines)
			draw_line(&b, &lines[i]);
		puts_(&b, "\033[K\r\n");
	}
	crow = cy - rowoff + 2;
	ccol = rx_of(&lines[cy], cx) - coloff + 1;
	if (pr_label) {
		const char *t = pr_text;
		int room = cols - 1 - (int)strlen(pr_label);
		if (room < 0)
			room = 0;
		if ((int)strlen(t) > room)
			t += strlen(t) - room;
		puts_(&b, "\033[7m");
		put(&b, pr_label, strlen(pr_label) < (size_t)cols ? strlen(pr_label) : (size_t)cols);
		puts_(&b, t);
		len = strlen(pr_label) + strlen(t);
		if (len > cols - 1)
			len = cols - 1;
		pad(&b, cols - len);
		puts_(&b, "\033[0m");
		crow = rows - 2;
		ccol = len + 1;
	} else if (msg[0]) {
		len = strlen(msg) + 4;
		if (len > cols)
			len = cols;
		pad(&b, (cols - len) / 2);
		puts_(&b, "\033[7m[ ");
		put(&b, msg, len - 4 > 0 ? len - 4 : 0);
		puts_(&b, " ]\033[0m");
	}
	puts_(&b, "\033[K\r\n");
	draw_help(&b, help1);
	puts_(&b, "\r\n");
	draw_help(&b, help2);
	snprintf(pos, sizeof pos, "\033[%d;%dH", crow, ccol);
	puts_(&b, pos);
	puts_(&b, "\033[?25h");
	write_all(1, b.b, b.len);
	free(b.b);
}

static int read_timeout(void)
{
	struct termios t = raw;
	unsigned char c;
	ssize_t n;
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 1;
	tcsetattr(0, TCSANOW, &t);
	n = read(0, &c, 1);
	tcsetattr(0, TCSANOW, &raw);
	return n == 1 ? c : -1;
}

static void draw(void);

static int read_key(void)
{
	unsigned char c;
	ssize_t n;
	int a, b, t, code;

	for (;;) {
		n = read(0, &c, 1);
		if (n == 1)
			break;
		if (n == 0) {
			errno = EIO;
			die("terminal closed");
		}
		if (errno != EAGAIN && errno != EINTR)
			die("read");
		if (resized) {
			resized = 0;
			draw();
		}
	}
	if (c != 27)
		return c;
	a = read_timeout();
	if (a != '[' && a != 'O')
		return 27;
	b = read_timeout();
	switch (b) {
	case 'A': return K_UP;
	case 'B': return K_DOWN;
	case 'C': return K_RIGHT;
	case 'D': return K_LEFT;
	case 'H': return K_HOME;
	case 'F': return K_END;
	}
	if (b < '0' || b > '9')
		return -1;
	code = b - '0';
	while ((t = read_timeout()) >= '0' && t <= '9')
		code = code * 10 + t - '0';
	while (t >= 0 && t != '~' && !((t >= 'A' && t <= 'Z') || (t >= 'a' && t <= 'z')))
		t = read_timeout();
	if (t != '~')
		return -1;
	switch (code) {
	case 1: case 7: return K_HOME;
	case 4: case 8: return K_END;
	case 3: return K_DEL;
	case 5: return K_PGUP;
	case 6: return K_PGDN;
	}
	return -1;
}

static int prompt(const char *label, char *out, size_t cap)
{
	size_t len = strlen(out);
	int c;

	pr_label = label;
	pr_text = out;
	for (;;) {
		draw();
		c = read_key();
		if (c == '\r' || c == '\n') {
			pr_label = NULL;
			return 1;
		}
		if (c == ctrl('c') || c == 27) {
			pr_label = NULL;
			snprintf(msg, sizeof msg, "Cancelled");
			return 0;
		}
		if ((c == 127 || c == 8) && len) {
			len--;
			while (len && cont(out[len]))
				len--;
			out[len] = 0;
		} else if (c >= 32 && c < 256 && c != 127 && len + 1 < cap) {
			out[len++] = c;
			out[len] = 0;
		}
	}
}

static int ask_yn(const char *label)
{
	int c;
	pr_label = label;
	pr_text = "";
	for (;;) {
		draw();
		c = read_key();
		if (c == 'y' || c == 'Y' || c == 'n' || c == 'N' || c == ctrl('c')) {
			pr_label = NULL;
			if (c == ctrl('c')) {
				snprintf(msg, sizeof msg, "Cancelled");
				return -1;
			}
			return c == 'y' || c == 'Y';
		}
	}
}

static void help_screen(void)
{
	static const char *const text[] = {
		"bedit - the Bishop OS text editor",
		"",
		"  ^G          show this help",
		"  ^O          write the file (you can change its name)",
		"  ^X          exit (asks to save if the file was modified)",
		"  ^W          search forward, wrapping at the end",
		"  ^K          cut the current line (repeat to cut several lines)",
		"  ^U          paste the cut lines above the cursor",
		"  ^Z          undo                 ^R          redo",
		"  ^C          show the cursor position",
		"  ^_          go to a line number",
		"  ^A / Home   start of line        ^E / End    end of line",
		"  ^Y / PgUp   previous page        ^V / PgDn   next page",
		"  ^D / Del    delete the character under the cursor",
		"",
		"Press any key to return.",
	};
	struct buf b = { 0 };
	size_t i;
	puts_(&b, "\033[H\033[2J");
	for (i = 0; i < sizeof text / sizeof *text; i++) {
		puts_(&b, text[i]);
		puts_(&b, "\r\n");
	}
	write_all(1, b.b, b.len);
	free(b.b);
	read_key();
}

static void quit(void)
{
	restore_term();
	exit(0);
}

static int choose_name(void)
{
	char name[PATH_LEN];
	strcpy(name, filename);
	if (!prompt("File Name to Write: ", name, sizeof name))
		return -1;
	if (!name[0]) {
		snprintf(msg, sizeof msg, "Cancelled");
		return -1;
	}
	strcpy(filename, name);
	return 0;
}

static void do_exit(void)
{
	int r;
	if (!modified)
		quit();
	r = ask_yn("Save modified buffer?  (Y/N, ^C to cancel) ");
	if (r < 0)
		return;
	if (r == 0)
		quit();
	if (!filename[0] && choose_name() < 0)
		return;
	if (save() == 0)
		quit();
}

static const char *find(const char *s, int len, const char *q, int qlen)
{
	int i;
	for (i = 0; i + qlen <= len; i++)
		if (!memcmp(s + i, q, qlen))
			return s + i;
	return NULL;
}

static void search(void)
{
	char q[sizeof query];
	const char *hit;
	int i, y, start, qlen;

	strcpy(q, query);
	if (!prompt("Search: ", q, sizeof q))
		return;
	if (!q[0]) {
		if (!query[0])
			return;
		strcpy(q, query);
	}
	strcpy(query, q);
	qlen = strlen(q);
	for (i = 0; i <= nlines; i++) {
		y = (cy + i) % nlines;
		start = i == 0 ? next_char(&lines[y], cx) : 0;
		if (i == 0 && cx == lines[y].len)
			start = lines[y].len + 1;
		if (start > lines[y].len)
			continue;
		hit = find(lines[y].s + start, lines[y].len - start, q, qlen);
		if (i == nlines && hit && hit - lines[y].s > cx)
			hit = NULL;
		if (hit) {
			if (cy + i >= nlines)
				snprintf(msg, sizeof msg, "Search Wrapped");
			cy = y;
			cx = hit - lines[y].s;
			return;
		}
	}
	snprintf(msg, sizeof msg, "\"%s\" not found", q);
}

static void cut_line(void)
{
	struct line *l = &lines[cy];
	int i;
	if (!cutting) {
		for (i = 0; i < ncut; i++)
			free(cutbuf[i].s);
		ncut = 0;
	}
	if (ncut == cutcap) {
		cutcap = cutcap ? cutcap * 2 : 16;
		cutbuf = xrealloc(cutbuf, cutcap * sizeof *cutbuf);
	}
	cutbuf[ncut].s = NULL;
	cutbuf[ncut].cap = 0;
	reserve(&cutbuf[ncut], l->len);
	memcpy(cutbuf[ncut].s, l->s, l->len + 1);
	cutbuf[ncut].len = l->len;
	ncut++;
	if (nlines == 1) {
		text_delete(l, 0, l->len);
	} else {
		line_delete(cy);
		if (cy >= nlines)
			cy = nlines - 1;
	}
	cx = 0;
	modified = 1;
}

static void paste(void)
{
	int i;
	for (i = 0; i < ncut; i++)
		line_insert(cy + i, cutbuf[i].s, cutbuf[i].len);
	cy += ncut;
	cx = 0;
	if (ncut)
		modified = 1;
}

static void go_to_line(void)
{
	char num[16] = "";
	int n;
	if (!prompt("Enter line number: ", num, sizeof num))
		return;
	n = atoi(num);
	if (n < 1)
		n = 1;
	if (n > nlines)
		n = nlines;
	cy = n - 1;
	cx = 0;
}

static void vertical(int dy)
{
	if (want < 0)
		want = rx_of(&lines[cy], cx);
	cy += dy;
	if (cy < 0)
		cy = 0;
	if (cy >= nlines)
		cy = nlines - 1;
	cx = x_of(&lines[cy], want);
}

static void process(int c)
{
	struct line *l = &lines[cy];
	char ch;
	int keep_want = 0, prev, before = nops;
	int word = c > 32 && c < 256 && c != 127, rub = c == 127 || c == 8 || c == K_DEL || c == ctrl('d');

	if (!(typed && cy == ty && cx == tx && ((word && typed == 1) || (rub && typed == c))))
		group++;

	switch (c) {
	case ctrl('x'):
		do_exit();
		break;
	case ctrl('o'):
		if (choose_name() == 0)
			save();
		break;
	case ctrl('w'):
		search();
		break;
	case ctrl('k'):
		cut_line();
		break;
	case ctrl('u'):
		paste();
		break;
	case ctrl('c'):
		snprintf(msg, sizeof msg, "line %d/%d (%d%%), col %d", cy + 1, nlines,
			 (cy + 1) * 100 / nlines, rx_of(l, cx) + 1);
		break;
	case ctrl('_'):
		go_to_line();
		break;
	case ctrl('z'):
		undo();
		break;
	case ctrl('r'):
		redo();
		break;
	case ctrl('g'):
		help_screen();
		break;
	case ctrl('a'):
	case K_HOME:
		cx = 0;
		break;
	case ctrl('e'):
	case K_END:
		cx = l->len;
		break;
	case ctrl('b'):
	case K_LEFT:
		if (cx > 0)
			cx = prev_char(l, cx);
		else if (cy > 0)
			cx = lines[--cy].len;
		break;
	case ctrl('f'):
	case K_RIGHT:
		if (cx < l->len)
			cx = next_char(l, cx);
		else if (cy < nlines - 1) {
			cy++;
			cx = 0;
		}
		break;
	case ctrl('p'):
	case K_UP:
		vertical(-1);
		keep_want = 1;
		break;
	case ctrl('n'):
	case K_DOWN:
		vertical(1);
		keep_want = 1;
		break;
	case ctrl('y'):
	case K_PGUP:
		vertical(-text_rows());
		keep_want = 1;
		break;
	case ctrl('v'):
	case K_PGDN:
		vertical(text_rows());
		keep_want = 1;
		break;
	case '\r':
	case '\n':
		line_insert(cy + 1, lines[cy].s + cx, lines[cy].len - cx);
		text_delete(&lines[cy], cx, lines[cy].len - cx);
		cy++;
		cx = 0;
		modified = 1;
		break;
	case 127:
	case 8:
		if (cx > 0) {
			prev = prev_char(l, cx);
			text_delete(l, prev, cx - prev);
			cx = prev;
			modified = 1;
		} else if (cy > 0) {
			cx = lines[cy - 1].len;
			text_insert(&lines[cy - 1], cx, l->s, l->len);
			line_delete(cy);
			cy--;
			modified = 1;
		}
		break;
	case ctrl('d'):
	case K_DEL:
		if (cx < l->len) {
			text_delete(l, cx, next_char(l, cx) - cx);
			modified = 1;
		} else if (cy < nlines - 1) {
			text_insert(l, cx, lines[cy + 1].s, lines[cy + 1].len);
			line_delete(cy + 1);
			modified = 1;
		}
		break;
	default:
		if (c == '\t' || (c >= 32 && c < 256 && c != 127)) {
			ch = c;
			text_insert(l, cx, &ch, 1);
			cx++;
			modified = 1;
		}
	}
	cutting = c == ctrl('k');
	if (nops > before && pos == nops) {
		ops[nops - 1].ey = cy;
		ops[nops - 1].ex = cx;
	}
	typed = word ? 1 : rub ? c : 0;
	ty = cy;
	tx = cx;
	if (!keep_want)
		want = -1;
}

static void on_fatal(int sig)
{
	restore_term();
	_exit(128 + sig);
}

static void on_resize(int sig)
{
	(void)sig;
	resized = 1;
}

static void raw_mode(void)
{
	struct sigaction sa = { on_fatal, 0, 0 };

	if (tcgetattr(0, &orig) < 0)
		die("terminal");
	raw = orig;
	raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
	raw.c_oflag &= ~OPOST;
	raw.c_cflag |= CS8;
	raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	if (tcsetattr(0, TCSAFLUSH, &raw) < 0)
		die("terminal");
	raw_on = 1;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGSEGV, &sa, NULL);
	sa.sa_handler = on_resize;
	sigaction(SIGWINCH, &sa, NULL);
	write(1, "\033[?1049h", 8);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 2) {
		dprintf(2, "usage: bedit [FILE]\n");
		return 2;
	}
	if (argc == 2) {
		if (strlen(argv[1]) >= PATH_LEN) {
			dprintf(2, "bedit: file name too long\n");
			return 1;
		}
		strcpy(filename, argv[1]);
		load();
	} else {
		line_insert(0, "", 0);
	}
	logging = 1;
	raw_mode();
	for (;;) {
		int c;
		draw();
		c = read_key();
		msg[0] = 0;
		process(c);
		if (cy >= nlines)
			cy = nlines - 1;
		if (cx > lines[cy].len)
			cx = lines[cy].len;
	}
}
