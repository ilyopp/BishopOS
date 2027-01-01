#include <errno.h>
#include <fcntl.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { A_NONE, A_LINE, A_LAST, A_RE, A_STEP };

struct addr {
	int type;
	long n, step;
	struct regex *re;
};

struct cmd {
	struct addr a1, a2;
	int neg, active;
	long end_line;
	char c;
	char *text, *label, *repl;
	struct regex *re;
	int global, nth, print, eflags;
	FILE *wf;
	long jump;
	unsigned char from[256], to[256];
};

struct buf {
	char *s;
	size_t len, cap;
};

static struct cmd *cmds;
static long ncmds;
static int quiet, extended, inplace, separate;
static const char *suffix = "";
static struct regex *last_re;
static struct buf ps, hs, queue;
static long lineno;
static int quit, quit_print = 1, exit_code;
static FILE *out;

static struct wfile {
	char *name;
	FILE *f;
} *wfiles;
static int nwfiles;

static void die(const char *fmt, const char *arg)
{
	dprintf(2, "sed: ");
	dprintf(2, fmt, arg);
	dprintf(2, "\n");
	exit(1);
}

static void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n);
	if (!p)
		die("%s", "out of memory");
	return p;
}

static void put(struct buf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

static void set(struct buf *b, const char *s, size_t n)
{
	b->len = 0;
	put(b, s, n);
}

static FILE *wopen(const char *name)
{
	int i;
	if (!strcmp(name, "/dev/stdout"))
		return stdout;
	if (!strcmp(name, "/dev/stderr"))
		return stderr;
	for (i = 0; i < nwfiles; i++)
		if (!strcmp(wfiles[i].name, name))
			return wfiles[i].f;
	wfiles = xrealloc(wfiles, (nwfiles + 1) * sizeof *wfiles);
	wfiles[nwfiles].name = strdup(name);
	if (!(wfiles[nwfiles].f = fopen(name, "w")))
		die("cannot write %s", name);
	return wfiles[nwfiles++].f;
}

static const char *p;

static void skip_blank(void)
{
	while (*p == ' ' || *p == '\t')
		p++;
}

static const char *bracket_end(const char *s)
{
	s++;
	if (*s == '^')
		s++;
	if (*s == ']')
		s++;
	for (; *s && *s != '\n'; s++) {
		if (*s == ']')
			return s;
		if (*s == '[' && (s[1] == ':' || s[1] == '.' || s[1] == '=')) {
			char close[3] = { s[1], ']', 0 };
			const char *e = strstr(s + 2, close);
			if (e)
				s = e + 1;
		}
	}
	return NULL;
}

static char *delimited(char delim, int is_re)
{
	const char *end;
	struct buf b = { 0 };
	put(&b, "", 0);
	while (*p && *p != delim) {
		if (*p == '\\' && p[1]) {
			if (p[1] == delim) {
				put(&b, p + 1, 1);
				p += 2;
				continue;
			}
			if (p[1] == 'n') {
				put(&b, "\n", 1);
				p += 2;
				continue;
			}
			if (is_re && p[1] == 't') {
				put(&b, "\t", 1);
				p += 2;
				continue;
			}
			put(&b, p, 2);
			p += 2;
			continue;
		}
		if (*p == '\n' && is_re)
			die("%s", "unterminated address regex");
		if (is_re && *p == '[' && (end = bracket_end(p))) {
			for (; p <= end; p++)
				if (*p == '\\' && p < end && (p[1] == 'n' || p[1] == 't'))
					put(&b, *++p == 'n' ? "\n" : "\t", 1);
				else
					put(&b, p, 1);
			continue;
		}
		put(&b, p++, 1);
	}
	if (*p != delim)
		die("unterminated `%s' command", is_re ? "regex" : "s");
	p++;
	return b.s;
}

static struct regex *used(struct regex *re)
{
	if (re)
		last_re = re;
	else if (!last_re)
		die("%s", "no previous regular expression");
	return last_re;
}

static struct regex *compile(const char *re, int icase)
{
	struct regex *r;
	if (!*re)
		return NULL;
	r = rx_compile(re, (extended ? RX_EXTENDED : 0) | (icase ? RX_ICASE : 0));
	if (!r)
		die("invalid regular expression: %s", re);
	return r;
}

static int address(struct addr *a)
{
	if (*p >= '0' && *p <= '9') {
		a->type = A_LINE;
		a->n = strtol(p, (char **)&p, 10);
		if (*p == '~') {
			p++;
			a->type = A_STEP;
			a->step = strtol(p, (char **)&p, 10);
		}
		return 1;
	}
	if (*p == '$') {
		p++;
		a->type = A_LAST;
		return 1;
	}
	if (*p == '/' || *p == '\\') {
		char d = *p == '\\' ? p[1] : '/', *re;
		int icase = 0;
		p += *p == '\\' ? 2 : 1;
		re = delimited(d, 1);
		if (*p == 'I') {
			icase = 1;
			p++;
		}
		a->type = A_RE;
		a->re = compile(re, icase);
		free(re);
		return 1;
	}
	return 0;
}

static char *read_label(void)
{
	const char *s;
	skip_blank();
	s = p;
	while (*p && *p != '\n' && *p != ';' && *p != '}')
		p++;
	while (p > s && (p[-1] == ' ' || p[-1] == '\t'))
		p--;
	{
		char *l = strndup(s, p - s);
		while (*p == ' ' || *p == '\t')
			p++;
		return l;
	}
}

static char *read_text(void)
{
	struct buf b = { 0 };
	put(&b, "", 0);
	skip_blank();
	if (*p == '\\') {
		p++;
		if (*p == '\n')
			p++;
	}
	while (*p && *p != '\n') {
		if (*p == '\\' && p[1]) {
			p++;
			if (*p == '\n') {
				put(&b, "\n", 1);
				p++;
				continue;
			}
		}
		put(&b, p++, 1);
	}
	return b.s;
}

static char *read_filename(void)
{
	const char *s;
	skip_blank();
	s = p;
	while (*p && *p != '\n')
		p++;
	return strndup(s, p - s);
}

static void parse(const char *script)
{
	long *stack = NULL, depth = 0, i, j;
	p = script;
	for (;;) {
		struct cmd *c;
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == ';')
			p++;
		if (!*p)
			break;
		if (*p == '#') {
			while (*p && *p != '\n')
				p++;
			continue;
		}
		cmds = xrealloc(cmds, (ncmds + 1) * sizeof *cmds);
		c = &cmds[ncmds];
		memset(c, 0, sizeof *c);
		if (address(&c->a1)) {
			skip_blank();
			if (*p == ',') {
				p++;
				skip_blank();
				if (*p == '+') {
					p++;
					c->a2.type = A_STEP;
					c->a2.n = strtol(p, (char **)&p, 10);
					c->a2.step = -1;
				} else if (!address(&c->a2))
					die("%s", "unexpected `,'");
			}
		}
		skip_blank();
		while (*p == '!') {
			c->neg = 1;
			p++;
			skip_blank();
		}
		c->c = *p++;
		switch (c->c) {
		case '{':
			stack = xrealloc(stack, (depth + 1) * sizeof *stack);
			stack[depth++] = ncmds;
			break;
		case '}':
			if (!depth)
				die("%s", "unexpected `}'");
			cmds[stack[--depth]].jump = ncmds + 1;
			break;
		case ':':
			if (c->a1.type)
				die("%s", ": doesn't want any addresses");
			c->label = read_label();
			if (!*c->label)
				die("%s", "\":\" lacks a label");
			break;
		case 'b': case 't': case 'T':
			c->label = read_label();
			break;
		case 'a': case 'i': case 'c':
			c->text = read_text();
			break;
		case 'r': case 'R':
			c->text = read_filename();
			break;
		case 'w': case 'W':
			c->text = read_filename();
			c->wf = wopen(c->text);
			break;
		case 'q': case 'Q': case 'l': case 'L':
			skip_blank();
			c->nth = *p >= '0' && *p <= '9' ? (int)strtol(p, (char **)&p, 10) : 0;
			break;
		case 's': {
			char d = *p++, *re;
			int icase = 0;
			re = delimited(d, 1);
			c->repl = delimited(d, 0);
			for (;;) {
				if (*p == 'g')
					c->global = 1, p++;
				else if (*p == 'p')
					c->print++, p++;
				else if (*p == 'i' || *p == 'I')
					icase = 1, p++;
				else if (*p == 'e' || *p == 'm' || *p == 'M')
					p++;
				else if (*p >= '0' && *p <= '9')
					c->nth = (int)strtol(p, (char **)&p, 10);
				else if (*p == 'w') {
					p++;
					c->text = read_filename();
					c->wf = wopen(c->text);
				} else
					break;
			}
			c->re = compile(re, icase);
			free(re);
			break;
		}
		case 'y': {
			char d = *p++, *a = delimited(d, 0), *b = delimited(d, 0);
			size_t k;
			if (strlen(a) != strlen(b))
				die("%s", "strings for `y' command are different lengths");
			for (k = 0; k < 256; k++)
				c->from[k] = k;
			for (k = 0; a[k]; k++)
				c->from[(unsigned char)a[k]] = b[k];
			free(a);
			free(b);
			break;
		}
		case '=': case 'd': case 'D': case 'g': case 'G': case 'h': case 'H': case 'n': case 'N':
		case 'p': case 'P': case 'x': case 'z': case 'F':
			break;
		default:
			die("unknown command: `%s'", (char[]){ c->c, 0 });
		}
		ncmds++;
		skip_blank();
		if (*p == '}' && c->c != '}')
			continue;
		if (*p && *p != '\n' && *p != ';' && *p != '#' && c->c != '{' && c->c != '}')
			die("extra characters after command: %s", p);
	}
	if (depth)
		die("%s", "unmatched `{'");
	for (i = 0; i < ncmds; i++)
		if (strchr("btT", cmds[i].c)) {
			cmds[i].jump = ncmds;
			if (*cmds[i].label) {
				for (j = 0; j < ncmds && !(cmds[j].c == ':' && !strcmp(cmds[j].label, cmds[i].label)); j++)
					;
				if (j == ncmds)
					die("can't find label for jump to `%s'", cmds[i].label);
				cmds[i].jump = j;
			}
		}
	free(stack);
}

static char **files;
static int nfiles, fidx;
static FILE *in;
static struct buf next;
static int have_next, next_nl, cur_nl;
static const char *cur_name = "-";

static int read_line(FILE *f, struct buf *b, int *nl)
{
	int ch;
	b->len = 0;
	put(b, "", 0);
	*nl = 0;
	while ((ch = getc(f)) != EOF) {
		if (ch == '\n') {
			*nl = 1;
			return 1;
		}
		char one = ch;
		put(b, &one, 1);
	}
	return b->len > 0;
}

static void finish_inplace(void);
static void start_inplace(const char *name);

static int open_next(void)
{
	while (fidx < nfiles) {
		const char *name = files[fidx++];
		if (in && in != stdin)
			fclose(in);
		in = !strcmp(name, "-") ? stdin : fopen(name, "r");
		if (!in) {
			dprintf(2, "sed: can't read %s: %s\n", name, strerror(errno));
			exit_code = 2;
			continue;
		}
		cur_name = name;
		if (inplace)
			start_inplace(name);
		return 1;
	}
	return 0;
}

static int fetch(void)
{
	for (;;) {
		if (in && read_line(in, &next, &next_nl))
			return 1;
		if (in && (inplace || separate))
			return 0;
		if (!open_next())
			return 0;
	}
}

static int last_line(void)
{
	if (!have_next)
		return 1;
	return 0;
}

static int next_line(struct buf *b)
{
	if (!have_next)
		return 0;
	set(b, next.s, next.len);
	cur_nl = next_nl;
	lineno++;
	have_next = fetch();
	return 1;
}

static char *tmpname;
static FILE *real_out;

static void start_inplace(const char *name)
{
	struct stat st;
	int fd;
	free(tmpname);
	tmpname = malloc(strlen(name) + 16);
	{
		unsigned k = (unsigned)getpid();
		int tries = 0;
		do
			sprintf(tmpname, "%s.sed%u", name, k + tries);
		while ((fd = open(tmpname, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0 && errno == EEXIST && ++tries < 100);
	}
	if (fd < 0 || !(out = fdopen(fd, "w")))
		die("couldn't open temporary file %s", tmpname);
	if (stat(name, &st) == 0)
		fchmod(fd, st.st_mode & 07777);
}

static void finish_inplace(void)
{
	if (!tmpname || out == real_out)
		return;
	fclose(out);
	if (*suffix) {
		char *bak = malloc(strlen(cur_name) + strlen(suffix) + 1);
		sprintf(bak, "%s%s", cur_name, suffix);
		if (rename(cur_name, bak) < 0)
			die("cannot rename %s", cur_name);
		free(bak);
	}
	if (rename(tmpname, cur_name) < 0)
		die("cannot rename %s", tmpname);
	free(tmpname);
	tmpname = NULL;
	out = real_out;
}

static int match_addr(struct addr *a)
{
	switch (a->type) {
	case A_LINE:
		return lineno == a->n;
	case A_LAST:
		return last_line();
	case A_STEP:
		return a->step <= 0 ? lineno == a->n : lineno >= a->n && (lineno - a->n) % a->step == 0;
	case A_RE:
		return rx_exec(used(a->re), ps.s);
	}
	return 1;
}

static int selected(struct cmd *c)
{
	int r;
	if (!c->a1.type)
		r = 1;
	else if (!c->a2.type)
		r = match_addr(&c->a1);
	else if (c->active) {
		r = 1;
		if (c->a2.type == A_LINE) {
			if (lineno >= c->a2.n)
				c->active = 0;
			if (lineno > c->a2.n)
				r = 1;
		} else if (c->a2.type == A_STEP && c->a2.step < 0) {
			if (lineno >= c->end_line)
				c->active = 0;
		} else if (match_addr(&c->a2))
			c->active = 0;
	} else if (match_addr(&c->a1)) {
		r = 1;
		c->active = 1;
		if (c->a2.type == A_LINE && c->a2.n <= lineno)
			c->active = 0;
		else if (c->a2.type == A_STEP && c->a2.step < 0) {
			c->end_line = lineno + c->a2.n;
			if (!c->a2.n)
				c->active = 0;
		}
	} else
		r = 0;
	return c->neg ? !r : r;
}

static void emit(const char *s, size_t n, int nl, FILE *f)
{
	fwrite(s, 1, n, f);
	if (nl)
		putc('\n', f);
}

static void flush_queue(void)
{
	if (queue.len)
		fwrite(queue.s, 1, queue.len, out);
	queue.len = 0;
}

static void queue_file(const char *name)
{
	FILE *f = fopen(name, "r");
	char b[4096];
	size_t n;
	if (!f)
		return;
	while ((n = fread(b, 1, sizeof b, f)) > 0)
		put(&queue, b, n);
	fclose(f);
}

static void list(const char *s, size_t n, int width)
{
	size_t k, col = 0;
	if (!width)
		width = 70;
	for (k = 0; k < n; k++) {
		char t[8];
		unsigned char ch = s[k];
		if (ch == '\\')
			strcpy(t, "\\\\");
		else if (ch == '\n')
			strcpy(t, "\\n");
		else if (ch == '\t')
			strcpy(t, "\\t");
		else if (ch < 32 || ch >= 127)
			sprintf(t, "\\%03o", ch);
		else
			t[0] = ch, t[1] = 0;
		if (width > 1 && col + strlen(t) > (size_t)width - 1) {
			fputs("\\\n", out);
			col = 0;
		}
		fputs(t, out);
		col += strlen(t);
	}
	fputs("$\n", out);
}

static int substitute(struct cmd *c)
{
	struct buf r = { 0 };
	const char *pos = ps.s, *prev_end = NULL, *sub[20];
	int count = 0, done = 0;
	struct regex *re = used(c->re);
	int ng = rx_groups(re);
	const char **cap = malloc(2 * (ng + 1) * sizeof *cap);
	put(&r, "", 0);
	while (pos <= ps.s + ps.len && rx_match(re, ps.s, pos, cap) == 1) {
		const char *ms = cap[0], *me = cap[1], *t;
		if (ms == me && ms == prev_end) {
			if (ms >= ps.s + ps.len)
				break;
			put(&r, pos, ms + 1 - pos);
			pos = ms + 1;
			continue;
		}
		count++;
		put(&r, pos, ms - pos);
		if (c->nth && count < c->nth) {
			put(&r, ms, me - ms);
		} else {
			int i;
			for (i = 0; i <= ng && i < 10; i++) {
				sub[2 * i] = cap[2 * i];
				sub[2 * i + 1] = cap[2 * i + 1];
			}
			for (t = c->repl; *t; t++) {
				if (*t == '&')
					put(&r, ms, me - ms);
				else if (*t == '\\' && t[1] >= '0' && t[1] <= '9') {
					int g = t[1] - '0';
					if (g <= ng && sub[2 * g])
						put(&r, sub[2 * g], sub[2 * g + 1] - sub[2 * g]);
					t++;
				} else if (*t == '\\' && t[1] == 'n') {
					put(&r, "\n", 1);
					t++;
				} else if (*t == '\\' && t[1] == 't') {
					put(&r, "\t", 1);
					t++;
				} else if (*t == '\\' && t[1]) {
					put(&r, t + 1, 1);
					t++;
				} else
					put(&r, t, 1);
			}
			done = 1;
		}
		prev_end = me;
		if (me == ms) {
			if (me >= ps.s + ps.len) {
				pos = me;
				break;
			}
			put(&r, me, 1);
			pos = me + 1;
		} else
			pos = me;
		if (done && !c->global)
			break;
	}
	free(cap);
	if (!done) {
		free(r.s);
		return 0;
	}
	if (pos < ps.s + ps.len)
		put(&r, pos, ps.s + ps.len - pos);
	free(ps.s);
	ps = r;
	return 1;
}

static void cycle(void)
{
	long pc = 0;
	int tflag = 0, del = 0;
	while (pc < ncmds && !quit) {
		struct cmd *c = &cmds[pc];
		if (c->c == '}' || c->c == ':' || !selected(c)) {
			pc = c->c == '{' ? c->jump : pc + 1;
			continue;
		}
		pc++;
		switch (c->c) {
		case '{':
			break;
		case '=':
			fprintf(out, "%ld\n", lineno);
			break;
		case 'a':
			put(&queue, c->text, strlen(c->text));
			put(&queue, "\n", 1);
			break;
		case 'i':
			fprintf(out, "%s\n", c->text);
			break;
		case 'c':
			if (!c->a2.type || !c->active || c->neg)
				fprintf(out, "%s\n", c->text);
			del = 1;
			goto end;
		case 'd':
			del = 1;
			goto end;
		case 'D': {
			char *nl = memchr(ps.s, '\n', ps.len);
			if (!nl) {
				del = 1;
				goto end;
			}
			{
				struct buf rest = { 0 };
				put(&rest, nl + 1, ps.s + ps.len - nl - 1);
				free(ps.s);
				ps = rest;
			}
			flush_queue();
			pc = 0;
			tflag = 0;
			continue;
		}
		case 'g':
			set(&ps, hs.s ? hs.s : "", hs.len);
			break;
		case 'G':
			put(&ps, "\n", 1);
			put(&ps, hs.s ? hs.s : "", hs.len);
			break;
		case 'h':
			set(&hs, ps.s, ps.len);
			break;
		case 'H':
			if (!hs.s)
				put(&hs, "", 0);
			put(&hs, "\n", 1);
			put(&hs, ps.s, ps.len);
			break;
		case 'x': {
			struct buf t = ps;
			ps = hs;
			hs = t;
			if (!ps.s)
				put(&ps, "", 0);
			break;
		}
		case 'z':
			ps.len = 0;
			ps.s[0] = 0;
			break;
		case 'F':
			fprintf(out, "%s\n", cur_name);
			break;
		case 'l':
			list(ps.s, ps.len, c->nth);
			break;
		case 'n':
			if (!quiet)
				emit(ps.s, ps.len, cur_nl, out);
			flush_queue();
			if (!next_line(&ps)) {
				quit = 1;
				quit_print = 0;
				goto end;
			}
			break;
		case 'N':
			if (!have_next) {
				quit = 1;
				goto end;
			}
			put(&ps, "\n", 1);
			{
				struct buf t = { 0 };
				next_line(&t);
				put(&ps, t.s, t.len);
				free(t.s);
			}
			break;
		case 'p':
			emit(ps.s, ps.len, 1, out);
			break;
		case 'P': {
			char *nl = memchr(ps.s, '\n', ps.len);
			emit(ps.s, nl ? (size_t)(nl - ps.s) : ps.len, 1, out);
			break;
		}
		case 'q':
			exit_code = c->nth;
			quit = 1;
			goto end;
		case 'Q':
			exit_code = c->nth;
			quit = 1;
			quit_print = 0;
			del = 1;
			goto end;
		case 'r':
			queue_file(c->text);
			break;
		case 'w':
			emit(ps.s, ps.len, 1, c->wf);
			break;
		case 'y': {
			size_t k;
			for (k = 0; k < ps.len; k++)
				ps.s[k] = c->from[(unsigned char)ps.s[k]];
			break;
		}
		case 's':
			if (substitute(c)) {
				tflag = 1;
				if (c->print)
					emit(ps.s, ps.len, 1, out);
				if (c->wf)
					emit(ps.s, ps.len, 1, c->wf);
			}
			break;
		case 'b':
			pc = c->jump;
			break;
		case 't':
			if (tflag) {
				tflag = 0;
				pc = c->jump;
			}
			break;
		case 'T':
			if (!tflag)
				pc = c->jump;
			else
				tflag = 0;
			break;
		}
	}
end:
	if (!del && !quiet && quit_print)
		emit(ps.s, ps.len, cur_nl, out);
	flush_queue();
}

static void run(void)
{
	have_next = fetch();
	for (;;) {
		while (!quit && next_line(&ps))
			cycle();
		if (inplace)
			finish_inplace();
		if (quit || !(inplace || separate) || !open_next())
			break;
		lineno = 0;
		have_next = fetch();
	}
}

static struct buf script;
static int have_script;

static void add_script(const char *text)
{
	put(&script, text, strlen(text));
	put(&script, "\n", 1);
	have_script = 1;
}

static void add_script_file(const char *name)
{
	FILE *f = strcmp(name, "-") ? fopen(name, "r") : stdin;
	char b[4096];
	size_t n;
	if (!f)
		die("couldn't open file %s", name);
	while ((n = fread(b, 1, sizeof b, f)) > 0)
		put(&script, b, n);
	put(&script, "\n", 1);
	if (f != stdin)
		fclose(f);
	have_script = 1;
}

int main(int argc, char **argv)
{
	char **rest = xrealloc(NULL, (argc + 1) * sizeof *rest);
	int i, n = 1;
	rest[0] = argv[0];
	out = real_out = stdout;
	put(&script, "", 0);
	for (i = 1; i < argc; i++) {
		char *a = argv[i];
		if (a[0] != '-' || !a[1]) {
			rest[n++] = a;
			continue;
		}
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (!strcmp(a, "-n") || !strcmp(a, "--quiet") || !strcmp(a, "--silent"))
			quiet = 1;
		else if (!strcmp(a, "-E") || !strcmp(a, "-r") || !strcmp(a, "--regexp-extended"))
			extended = 1;
		else if (!strcmp(a, "-s") || !strcmp(a, "--separate"))
			separate = 1;
		else if (!strncmp(a, "--in-place", 10)) {
			inplace = 1;
			suffix = a[10] == '=' ? a + 11 : "";
		} else if (!strcmp(a, "--expression") && i + 1 < argc)
			add_script(argv[++i]);
		else if (!strncmp(a, "--expression=", 13))
			add_script(a + 13);
		else if (!strcmp(a, "--file") && i + 1 < argc)
			add_script_file(argv[++i]);
		else if (!strncmp(a, "--file=", 7))
			add_script_file(a + 7);
		else if (a[1] != '-') {
			const char *f;
			for (f = a + 1; *f; f++) {
				if (*f == 'n')
					quiet = 1;
				else if (*f == 'E' || *f == 'r')
					extended = 1;
				else if (*f == 's')
					separate = 1;
				else if (*f == 'i') {
					inplace = 1;
					suffix = f + 1;
					break;
				} else if (*f == 'e' || *f == 'f') {
					const char *v = f[1] ? f + 1 : i + 1 < argc ? argv[++i] : NULL;
					if (!v)
						die("option requires an argument -- %s", (char[]){ *f, 0 });
					if (*f == 'e')
						add_script(v);
					else
						add_script_file(v);
					break;
				} else if (*f != 'u')
					die("unknown option -- %s", (char[]){ *f, 0 });
			}
		} else
			die("unknown option %s", a);
	}
	while (i < argc)
		rest[n++] = argv[i++];
	rest[n] = NULL;
	argv = rest;
	argc = n;
	i = 1;
	if (!have_script) {
		if (i >= argc) {
			dprintf(2, "usage: sed [-nEis] [-e script] [-f file] [script] [file...]\n");
			return 1;
		}
		put(&script, argv[i], strlen(argv[i]));
		i++;
	}
	parse(script.s);
	files = argv + i;
	nfiles = argc - i;
	if (!nfiles) {
		static char *dash[] = { "-" };
		if (inplace)
			die("%s", "no input files");
		files = dash;
		nfiles = 1;
	}
	put(&ps, "", 0);
	run();
	fflush(stdout);
	for (i = 0; i < nwfiles; i++)
		fclose(wfiles[i].f);
	return exit_code;
}
