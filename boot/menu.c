#include "boot.h"

static struct entry entries[MAX_ENTRIES];
static int count, timeout = 3;
static char conf[4096];

int slen(const char *s)
{
	int n = 0;
	while (s[n])
		n++;
	return n;
}

void scopy(char *d, const char *s, int size)
{
	int i;
	for (i = 0; i < size - 1 && s[i] && s[i] != '\n' && s[i] != '\r'; i++)
		d[i] = s[i];
	d[i] = 0;
}

static int word(const char *l, const char *w)
{
	int n = slen(w), i;
	for (i = 0; i < n; i++)
		if (l[i] != w[i])
			return 0;
	return l[n] == ' ' || l[n] == '\t';
}

static const char *arg(const char *l)
{
	while (*l && *l != ' ' && *l != '\t')
		l++;
	while (*l == ' ' || *l == '\t')
		l++;
	return l;
}

static void load(void)
{
	int n = file_read("\\EFI\\bishop\\boot.cfg", conf, sizeof conf - 1);
	char *l = conf;
	struct entry *e = 0;
	if (n > 0) {
		conf[n] = 0;
		while (*l) {
			while (*l == ' ' || *l == '\t')
				l++;
			if (word(l, "timeout")) {
				const char *v = arg(l);
				timeout = 0;
				while (*v >= '0' && *v <= '9')
					timeout = timeout * 10 + *v++ - '0';
			} else if (word(l, "title") && count < MAX_ENTRIES - 3) {
				e = &entries[count++];
				e->kind = E_KERNEL;
				scopy(e->title, arg(l), sizeof e->title);
				scopy(e->kernel, "\\EFI\\bishop\\kernel.efi", sizeof e->kernel);
			} else if (e && word(l, "kernel"))
				scopy(e->kernel, arg(l), sizeof e->kernel);
			else if (e && word(l, "options"))
				scopy(e->options, arg(l), sizeof e->options);
			while (*l && *l != '\n')
				l++;
			if (*l)
				l++;
		}
	}
	if (!count) {
		e = &entries[count++];
		e->kind = E_KERNEL;
		scopy(e->title, "Bishop OS", sizeof e->title);
		scopy(e->kernel, "\\EFI\\bishop\\kernel.efi", sizeof e->kernel);
	}
	count = add_platform_entries(entries, count, MAX_ENTRIES);
}

static void center(int row, const char *s, int bright)
{
	int c = (con_cols - slen(s)) / 2;
	con_at(row, c < 0 ? 0 : c);
	con_text(s, bright);
}

static void line(int row, int i, int sel)
{
	char buf[80];
	int w = 50, n, j;
	if (w > con_cols - 4)
		w = con_cols - 4;
	buf[0] = i == sel ? '>' : ' ';
	buf[1] = ' ';
	n = slen(entries[i].title);
	for (j = 0; j < w - 2; j++)
		buf[j + 2] = j < n ? entries[i].title[j] : ' ';
	buf[w] = 0;
	con_at(row, (con_cols - w) / 2);
	con_text(buf, i == sel);
}

static void footer(int left)
{
	char buf[80];
	const char *a = "Up/Down choose, Enter start", *b = firmware;
	int i;
	for (i = 0; i < con_cols - 1 && i < (int)sizeof buf - 1; i++)
		buf[i] = ' ';
	buf[i] = 0;
	con_at(con_rows - 1, 0);
	con_text(buf, 0);
	con_at(con_rows - 1, 1);
	con_text(a, 0);
	if (left >= 0) {
		char t[40] = "   starting in ";
		int n = slen(t);
		if (left >= 10)
			t[n++] = '0' + left / 10;
		t[n++] = '0' + left % 10;
		t[n++] = 's';
		t[n] = 0;
		con_text(t, 0);
	}
	con_at(con_rows - 1, con_cols - slen(b) - 2);
	con_text(b, 1);
}

void menu(void)
{
	int sel = 0, left, i, top, k;
	load();
	left = timeout;
	if (!timeout)
		goto go;
	for (;;) {
		con_clear();
		top = (con_rows - count) / 2 - 1;
		if (top < 3)
			top = 3;
		center(top - 2, "Bishop OS", 1);
		for (i = 0; i < count; i++)
			line(top + i, i, sel);
		for (;;) {
			footer(left);
			k = key_wait(left >= 0 ? 1000 : -1);
			if (k == KEY_NONE) {
				if (left > 0 && --left == 0)
					goto go;
				continue;
			}
			left = -1;
			if (k == KEY_UP || k == KEY_DOWN) {
				i = sel;
				sel = (sel + (k == KEY_UP ? count - 1 : 1)) % count;
				line(top + i, i, sel);
				line(top + sel, sel, sel);
			} else if (k == KEY_ENTER)
				break;
		}
go:
		{
			const char *err;
			con_at(con_rows - 1, 1);
			con_text("Starting, please wait                         ", 1);
			err = start(&entries[sel]);
			con_clear();
			center(con_rows / 2 - 1, entries[sel].title, 1);
			center(con_rows / 2, err ? err : "It did not start", 0);
			center(con_rows / 2 + 2, "Press a key", 0);
			key_wait(-1);
			left = -1;
		}
	}
}
