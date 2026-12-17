#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

struct input {
	FILE *f;
	int ended, feed;
};

struct cell {
	char *s;
	size_t n, cap;
	int used;
	long number;
};

static long columns = 1, length = 66, width = 72, margin, first_page = 1, last_page = LONG_MAX;
static long digits = 5, number_width, column_width, body, number, page, row, pending, position, gap = 1;
static int across, merge, twice, feeds, bare, quiet, numbered, join, wide, wrap, mute, status;
static int number_sep = '\t', sep = -1;
static const char *title;
static char date[64];

static void *need(void *p)
{
	if (!p) {
		fprintf(stderr, "pr: out of memory\n");
		exit(1);
	}
	return p;
}

static void put(int c)
{
	if (!mute)
		putchar(c);
}

static void flush(void)
{
	long goal = position + pending, stop;
	if (wrap)
		while (goal - position > 1 && (stop = position / 8 * 8 + 8) <= goal) {
			put('\t');
			position = stop;
		}
	for (; position < goal; position++)
		put(' ');
	pending = 0;
}

static void emit(int c)
{
	if (c == ' ') {
		pending++;
		return;
	}
	flush();
	put(c);
	position += c >= ' ' && c != 127 && (c & 0xc0) != 0x80;
}

static void newline(void)
{
	if (columns == 1)
		flush();
	pending = position = 0;
	put('\n');
}

static int get(struct input *in, struct cell *c)
{
	int ch = EOF, any = 0;
	c->n = 0;
	c->used = 0;
	if (in->ended || in->feed)
		return 0;
	while ((ch = getc(in->f)) != EOF && ch != '\n' && ch != '\f') {
		any = 1;
		if (c->n == c->cap)
			c->s = need(realloc(c->s, c->cap = c->cap * 2 + 128));
		c->s[c->n++] = ch;
	}
	if (ch == '\f') {
		in->feed = 1;
		ch = getc(in->f);
		if (ch != '\n' && ch != EOF)
			ungetc(ch, in->f);
		if (!any)
			return 0;
	} else if (ch == EOF && !any) {
		in->ended = 1;
		return 0;
	}
	c->used = 1;
	return 1;
}

static int ready(struct input *in)
{
	int c;
	if (in->ended)
		return 0;
	if ((c = getc(in->f)) == EOF) {
		in->ended = 1;
		return 0;
	}
	ungetc(c, in->f);
	return 1;
}

static void print_number(long n)
{
	char buf[32];
	int len = snprintf(buf, sizeof buf, "%*ld", (int)digits, n);
	for (char *p = buf + len - digits; *p; p++)
		emit(*p);
	if (number_sep != '\t' || columns == 1) {
		emit(number_sep);
		return;
	}
	for (long i = digits; i < number_width; i++)
		emit(' ');
}

static void print_cell(struct cell *c, long room)
{
	long at = numbered && !merge && !join ? number_width : 0;
	for (size_t i = 0; i < c->n; i++) {
		unsigned char ch = c->s[i];
		long next = at + ((ch & 0xc0) != 0x80);
		if (ch == '\t' && (wrap || (join && sep != '\t'))) {
			for (next = at / 8 * 8 + 8; at < next && (join || at < room); at++)
				emit(' ');
			continue;
		}
		if (wrap && next > room)
			break;
		at = next;
		emit(ch);
	}
}

static void print_row(struct cell *c, int last)
{
	long done = 0, room = column_width;
	position = 0;
	pending = margin;
	if (numbered && merge)
		print_number(number++);
	for (long i = 0; i < columns; i++) {
		if (!c[i].used && !(merge && sep != ' '))
			continue;
		for (; done < i; done++) {
			long start = margin + (merge ? number_width : 0) + (done + 1) * (column_width + gap) - gap;
			if (!join && start > position)
				pending = start - position;
			if (sep == ' ') {
				pending++;
			} else if (sep) {
				flush();
				put(sep);
				position += sep != '\t';
			}
			flush();
		}
		if (numbered && !merge)
			print_number(c[i].number);
		if (c[i].used)
			print_cell(&c[i], room);
	}
	newline();
	row++;
	if (twice && row < body && !(last && bare)) {
		put('\n');
		row++;
	}
}

static void begin(const char *name)
{
	char num[32];
	long space;
	page++;
	row = 0;
	mute = page < first_page || page > last_page;
	if (bare)
		return;
	space = width - (long)strlen(date) - (long)strlen(name) - snprintf(num, sizeof num, "Page %ld", page);
	if (space < 0)
		space = 0;
	if (mute)
		return;
	printf("\n\n%*s%s%*s%s%*s%s\n\n\n", (int)margin, "", date, (int)(space / 2), " ", name,
		(int)(space - space / 2), " ", num);
}

static void finish(void)
{
	if (bare)
		return;
	if (feeds) {
		put('\f');
		return;
	}
	for (; row < body + 5; row++)
		put('\n');
}

static void stamp(FILE *f, int now)
{
	struct stat st;
	time_t t = time(NULL);
	if (!now && !fstat(fileno(f), &st) && S_ISREG(st.st_mode))
		t = st.st_mtime;
	strftime(date, sizeof date, "%Y-%m-%d %H:%M", localtime(&t));
}

static void together(struct input *in)
{
	struct cell *c = need(calloc(columns, sizeof *c));
	stamp(NULL, 1);
	for (;;) {
		int more = 0;
		for (long i = 0; i < columns; i++) {
			in[i].feed = 0;
			more |= ready(&in[i]);
		}
		if (!more || page >= last_page)
			break;
		begin(title ? title : "");
		while (row + (twice && body > 1) < body) {
			int any = 0;
			for (long i = 0; i < columns; i++)
				any |= get(&in[i], &c[i]);
			if (!any)
				break;
			print_row(c, 0);
		}
		finish();
	}
}

static void alone(struct input *in, const char *name)
{
	long rows = twice && body > 1 ? body / 2 : body;
	struct cell *c = need(calloc(columns * rows, sizeof *c)), *line = need(calloc(columns, sizeof *line));
	page = 0;
	number = 1;
	stamp(in->f, in->f == stdin);
	while (ready(in) && page < last_page) {
		long n = 0;
		in->feed = 0;
		begin(title ? title : in->f == stdin ? "" : name);
		if (columns == 1) {
			while (row + (twice && body > 1) < body && get(in, c)) {
				c->number = number++;
				print_row(c, 0);
			}
		} else {
			while (n < columns * rows && get(in, &c[n]))
				c[n++].number = number++;
			for (long r = 0; r < (n + columns - 1) / columns; r++) {
				long at = r;
				for (long i = 0; i < columns; i++) {
					long tall = n / columns + (i < n % columns);
					if (across)
						at = r * columns + i;
					line[i].used = 0;
					if (across ? at < n : r < tall)
						line[i] = c[at];
					at += tall;
				}
				print_row(line, r + 1 == (n + columns - 1) / columns && !ready(in));
			}
		}
		if (bare && in->feed)
			put('\f');
		finish();
	}
	for (long i = 0; i < columns * rows; i++)
		free(c[i].s);
	free(c);
	free(line);
}

static long value(const char *s, long low)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (!isdigit((unsigned char)*s) || *end || n < low || n > 100000) {
		fprintf(stderr, "pr: invalid number: '%s'\n", s);
		exit(1);
	}
	return n;
}

static void pages(char *s)
{
	char *end = strchr(s, ':');
	if (end) {
		*end = 0;
		last_page = value(end + 1, 1);
	}
	first_page = value(s, 1);
}

int main(int argc, char **argv)
{
	char **file = need(calloc(argc + 1, sizeof *file));
	struct input *in;
	long files = 0, good = 0;
	int only = 0;
	for (int i = 1; i < argc; i++) {
		char *p = argv[i];
		if (!only && *p == '+' && isdigit((unsigned char)p[1])) {
			pages(p + 1);
			continue;
		}
		if (only || *p != '-' || !p[1]) {
			file[files++] = p;
			continue;
		}
		if (!strcmp(p, "--")) {
			only = 1;
			continue;
		}
		for (p++; *p; p++) {
			char *arg;
			if (isdigit((unsigned char)*p)) {
				columns = strtol(p, &arg, 10);
				if (columns < 1 || columns > 1000)
					goto usage;
				p = arg - 1;
				continue;
			}
			if (strchr("hlow", *p)) {
				arg = p[1] ? p + 1 : argv[++i];
				if (!arg)
					goto usage;
				if (*p == 'h')
					title = arg;
				else if (*p == 'l')
					length = value(arg, 1);
				else if (*p == 'o')
					margin = value(arg, 0);
				else
					width = value(arg, 1), wide = 1;
				break;
			}
			switch (*p) {
			case 'a': across = 1; break;
			case 'd': twice = 1; break;
			case 'F': case 'f': feeds = 1; break;
			case 'm': merge = 1; break;
			case 'r': quiet = 1; break;
			case 't': bare = 1; break;
			case 'n':
				numbered = 1;
				if (p[1] && !isdigit((unsigned char)p[1]))
					number_sep = (unsigned char)*++p;
				if (p[1]) {
					digits = value(p + 1, 1);
					if (digits > 20)
						goto usage;
				}
				p += strlen(p) - 1;
				break;
			case 's':
				sep = p[1] ? (unsigned char)*++p : '\t';
				break;
			default:
				goto usage;
			}
		}
	}
	if (merge && (across || columns > 1)) {
		fprintf(stderr, "pr: cannot use -m with columns\n");
		return 1;
	}
	if (across && columns == 1)
		goto usage;
	if (!files)
		file[files++] = "-";
	in = need(calloc(files, sizeof *in));
	if (length <= 10)
		bare = 1;
	body = bare ? length : length - 10;
	if (numbered)
		number_width = digits + (number_sep == '\t' ? 8 - digits % 8 : 1);
	for (long i = 0; i < files; i++) {
		struct stat st;
		in[good].f = strcmp(file[i], "-") ? fopen(file[i], "r") : stdin;
		if (in[good].f && !fstat(fileno(in[good].f), &st) && S_ISDIR(st.st_mode)) {
			if (!quiet)
				fprintf(stderr, "pr: %s: Is a directory\n", file[i]);
			fclose(in[good].f);
			status = 1;
		} else if (!in[good].f) {
			if (!quiet) {
				fprintf(stderr, "pr: ");
				perror(file[i]);
			}
			status = 1;
		} else {
			file[good++] = file[i];
		}
	}
	if (!good)
		return status;
	if (merge)
		columns = good;
	join = sep >= 0 && !wide;
	if (sep < 0)
		sep = ' ';
	else if (wide && sep == '\t')
		sep = gap = 0;
	wrap = !join && (columns > 1 || (merge && wide));
	column_width = (width - (merge ? number_width : 0) - (columns - 1) * gap) / columns;
	if (!join && columns > 1 && column_width - (merge ? 0 : number_width) < 1) {
		fprintf(stderr, "pr: the page is too narrow\n");
		return 1;
	}
	number = 1;
	if (merge)
		together(in);
	else
		for (long i = 0; i < good; i++)
			alone(&in[i], file[i]);
	for (long i = 0; i < good; i++)
		if (ferror(in[i].f)) {
			fprintf(stderr, "pr: ");
			perror(file[i]);
			status = 1;
		}
	return status;
usage:
	fprintf(stderr, "usage: pr [+FIRST[:LAST]] [-COLUMNS] [-adFmrt] [-h TITLE] [-l LENGTH] [-n[SEP][DIGITS]] [-o MARGIN]\n"
		"          [-s[CHAR]] [-w WIDTH] [FILE...]\n");
	return 1;
}
