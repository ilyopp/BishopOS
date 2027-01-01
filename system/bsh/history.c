#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include "bsh.h"

struct entry {
	char *text;
	time_t when;
	int saved;
};

static struct entry *hist;
static int count, cap, base = 1, from_file;

static int limit(const char *name, int def)
{
	const char *v = var_get(name);
	char *e;
	long n;
	if (!v || !*v)
		return v ? -1 : def;
	n = strtol(v, &e, 10);
	return *e ? def : n < 0 ? -1 : n > 1 << 24 ? 1 << 24 : (int)n;
}

static void drop(int i, int n)
{
	int k;
	if (!n)
		return;
	for (k = i; k < i + n; k++)
		free(hist[k].text);
	memmove(hist + i, hist + i + n, (count - i - n) * sizeof *hist);
	count -= n;
}

static void trim(void)
{
	int max = limit("HISTSIZE", 1000), extra;
	if (max < 0 || count <= max)
		return;
	extra = count > max + 64 || max < 64 ? count - max : 0;
	if (!extra)
		return;
	drop(0, extra);
	base += extra;
}

static void push(const char *line, size_t n, time_t when, int saved)
{
	if (count == cap) {
		cap = cap ? cap * 2 : 128;
		hist = xrealloc(hist, cap * sizeof *hist);
	}
	hist[count].text = xstrndup(line, n);
	hist[count].saved = saved;
	hist[count++].when = when;
	trim();
}

static int has_word(const char *list, const char *word)
{
	size_t n = strlen(word);
	const char *p = list;
	for (; p && (p = strstr(p, word)); p += n)
		if ((p == list || p[-1] == ':') && (!p[n] || p[n] == ':'))
			return 1;
	return 0;
}

static int ignored(const char *line)
{
	const char *list = var_get("HISTIGNORE"), *last = count ? hist[count - 1].text : "";
	struct sbuf b = { 0 };
	int hit = 0;
	if (!list || !*list)
		return 0;
	for (; !hit; list++) {
		if (*list && *list != ':') {
			if (*list == '\\' && list[1]) {
				sb_putc(&b, *list++);
				sb_putc(&b, *list);
			} else if (*list == '&') {
				const char *s;
				for (s = last; *s; s++) {
					if (strchr("*?[\\", *s))
						sb_putc(&b, '\\');
					sb_putc(&b, *s);
				}
			} else {
				sb_putc(&b, *list);
			}
			continue;
		}
		hit = b.len && glob_match(b.s, line);
		b.len = 0;
		if (!*list)
			break;
	}
	free(b.s);
	return hit;
}

static char *one_line(const char *s, size_t n)
{
	static const char *const open[] = { "then", "do", "else", "elif", "in", "if", "while", "until", "{", "!", NULL };
	struct sbuf b = { 0 };
	size_t i, w;
	char quote = 0;
	int k, joined;
	for (i = 0; i + 1 < n; i++)
		if (s[i] == '<' && s[i + 1] == '<')
			return xstrndup(s, n);
	for (i = 0; i < n; i++) {
		if (s[i] == '\\' && quote != '\'' && i + 1 < n) {
			if (s[i + 1] != '\n')
				sb_put(&b, s + i, 2);
			i++;
			continue;
		}
		if (quote) {
			if (s[i] == quote)
				quote = 0;
		} else if (s[i] == '\'' || s[i] == '"' || s[i] == '`') {
			quote = s[i];
		} else if (s[i] == '#' && (!i || strchr(" \t\n;", s[i - 1]))) {
			return free(b.s), xstrndup(s, n);
		} else if (s[i] == '\n') {
			while (b.len && strchr(" \t", b.s[b.len - 1]))
				b.len--;
			for (w = b.len; w && !strchr(" \t;|&(){", b.s[w - 1]); w--)
				;
			joined = !b.len || strchr(";|&({", b.s[b.len - 1]);
			if (b.len > 1 && b.s[b.len - 1] == ')' && b.s[b.len - 2] == '(')
				joined = 1;
			for (k = 0; open[k] && !joined; k++)
				joined = b.len - w == strlen(open[k]) && !strncmp(b.s + w, open[k], b.len - w);
			sb_puts(&b, joined ? " " : "; ");
			while (i + 1 < n && strchr(" \t\n", s[i + 1]))
				i++;
			continue;
		}
		sb_putc(&b, s[i]);
	}
	return sb_take(&b);
}

void history_add(const char *line)
{
	size_t n = strlen(line);
	const char *ctl = var_get("HISTCONTROL");
	char *s;
	int i, both, skip;
	while (n && line[n - 1] == '\n')
		n--;
	if (!n || strspn(line, " \t\n") >= n)
		return;
	s = memchr(line, '\n', n) && option_shopt("cmdhist") && !option_shopt("lithist") ? one_line(line, n) :
	    xstrndup(line, n);
	both = ctl && has_word(ctl, "ignoreboth");
	skip = ctl && *s == ' ' && (both || has_word(ctl, "ignorespace"));
	skip |= count && (both || (ctl && has_word(ctl, "ignoredups"))) && !strcmp(hist[count - 1].text, s);
	if (!skip && !ignored(s)) {
		if (ctl && has_word(ctl, "erasedups"))
			for (i = count - 1; i >= 0; i--)
				if (!strcmp(hist[i].text, s))
					drop(i, 1);
		push(s, strlen(s), time(NULL), 0);
	}
	free(s);
}

int history_count(void)
{
	return count;
}

const char *history_entry(int i)
{
	return hist[i].text;
}

int history_base(void)
{
	return base;
}

void history_clear(void)
{
	drop(0, count);
	base = 1;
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

static int stamp(const char *p)
{
	return *p == '#' && p[1] >= '0' && p[1] <= '9';
}

static int load_file(const char *path, int skip)
{
	char *text, *p, *nl;
	time_t when = 0;
	int lines = 0;
	if (read_file(path, &text) < 0)
		return -1;
	for (p = text; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		lines++;
		if (stamp(p))
			when = atol(p + 1);
		else if (lines > skip && *p)
			push(p, strlen(p), when, 1);
		if (!nl)
			break;
	}
	free(text);
	from_file = lines;
	return 0;
}

void history_load(void)
{
	char *path = history_path();
	if (path)
		load_file(path, 0);
	free(path);
}

static int write_file(const char *path, int append)
{
	const char *f = var_get("HISTTIMEFORMAT");
	struct sbuf b = { 0 };
	char num[32];
	int i, fd, n = 0, st = 0;
	for (i = 0; i < count; i++) {
		if (append && hist[i].saved)
			continue;
		if (f) {
			snprintf(num, sizeof num, "#%ld\n", (long)hist[i].when);
			sb_puts(&b, num);
			n++;
		}
		sb_puts(&b, hist[i].text);
		sb_putc(&b, '\n');
		n++;
	}
	if (append && !n)
		return 0;
	fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : 0), 0600);
	if (fd < 0) {
		free(b.s);
		return -1;
	}
	flock(fd, LOCK_EX);
	if ((!append && ftruncate(fd, 0) < 0 && errno != EINVAL) || (b.len && write_all(fd, b.s, b.len) < 0))
		st = -1;
	close(fd);
	free(b.s);
	if (st == 0) {
		from_file = (append ? from_file : 0) + n;
		for (i = 0; i < count; i++)
			hist[i].saved = 1;
	}
	return st;
}

static void cut_file(const char *path)
{
	int max = limit("HISTFILESIZE", limit("HISTSIZE", 1000)), lines = 0, fd;
	char *text, *p, *end, *q;
	struct stat st;
	if (max < 0)
		return;
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return;
	flock(fd, LOCK_EX);
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || read_file(path, &text) < 0) {
		close(fd);
		return;
	}
	p = end = text + strlen(text);
	while (p > text && lines < max)
		if (*--p == '\n' && p[1] && !stamp(p + 1) && ++lines == max)
			break;
	if (!max || lines == max) {
		if (max) {
			for (q = p; q > text && q[-1] != '\n'; q--)
				;
			p = stamp(q) ? q : p + 1;
		}
		if (p > text && write_all(fd, p, end - p) == 0)
			ftruncate(fd, end - p);
	}
	free(text);
	close(fd);
}

void history_save(void)
{
	char *path = history_path();
	if (path && write_file(path, 1) == 0)
		cut_file(path);
	free(path);
}

static int fail(const char *what, const char *why)
{
	sherr("history: %s: %s\n", what, why);
	return 1;
}

static int offset(const char *s, int *out)
{
	char *e;
	long n = strtol(s, &e, 10);
	if (e == s || *e)
		return -1;
	n = n < 0 ? count + n : n - base;
	if (n < 0 || n >= count)
		return -1;
	*out = n;
	return 0;
}

static int delete_range(char *arg)
{
	char *dash = strchr(arg + 1, '-');
	int a, b;
	if (dash)
		*dash = 0;
	if (offset(arg, &a) < 0 || (dash && offset(dash + 1, &b) < 0)) {
		if (dash)
			*dash = '-';
		return fail(arg, "history position out of range");
	}
	if (!dash)
		b = a;
	if (b < a)
		return fail(arg, "history position out of range");
	drop(a, b - a + 1);
	return 0;
}

int b_history(int argc, char **argv)
{
	const char *f = var_get("HISTTIMEFORMAT"), *c;
	char *path, *e, *out, when[256];
	int i, k, mode = 0, st = 0;
	long n;
	struct sbuf b = { 0 };
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'c') {
				history_clear();
				mode = mode ? mode : 'c';
			} else if (*c == 'd') {
				path = c[1] ? argv[i] + (c + 1 - argv[i]) : i + 1 < argc ? argv[++i] : NULL;
				return path ? delete_range(path) : (fail("-d", "option requires an argument"), 2);
			} else if (strchr("anrwps", *c)) {
				if (mode && mode != 'c' && mode != *c) {
					sherr("history: cannot use more than one of -anrw\n");
					return 1;
				}
				mode = *c;
			} else {
				sherr("history: -%c: invalid option\n", *c);
				return 2;
			}
		}
	}
	if (mode == 'c')
		return 0;
	if (mode == 's') {
		for (; i < argc; i++) {
			sb_puts(&b, argv[i]);
			if (i + 1 < argc)
				sb_putc(&b, ' ');
		}
		if (history_typed && count && cmd_seq == history_typed)
			drop(count - 1, 1);
		history_typed = 0;
		if (b.len)
			push(b.s, b.len, time(NULL), 0);
		free(b.s);
		return 0;
	}
	if (mode == 'p') {
		if (history_typed && count && cmd_seq == history_typed)
			drop(count - 1, 1);
		history_typed = 0;
		for (; i < argc; i++) {
			k = history_expand(argv[i], &out);
			if (k < 0) {
				st = 1;
				continue;
			}
			printf("%s\n", out);
			free(out);
		}
		return st;
	}
	if (mode) {
		path = i < argc ? xstrdup(argv[i]) : history_path();
		if (!path)
			return 0;
		if (mode == 'w')
			st = write_file(path, 0);
		else if (mode == 'a')
			st = write_file(path, 1);
		else
			st = load_file(path, mode == 'n' ? from_file : 0);
		if (st < 0)
			fail(path, strerror(errno));
		free(path);
		return st < 0;
	}
	n = count;
	if (i < argc) {
		n = strtol(argv[i], &e, 10);
		if (*e || e == argv[i] || n < 0)
			return fail(argv[i], "numeric argument required");
	}
	for (k = n < count ? count - n : 0; k < count; k++) {
		when[0] = 0;
		if (f && *f) {
			struct tm *tm = localtime(&hist[k].when);
			if (!hist[k].when)
				strcpy(when, "??");
			else if (!tm || !strftime(when, sizeof when, f, tm))
				when[0] = 0;
		}
		printf("%5d  %s%s\n", base + k, when, hist[k].text);
	}
	return 0;
}

static void split(const char *s, struct strv *out)
{
	const char *p = s, *q;
	char quote;
	int depth;
	for (;;) {
		while (*p && strchr(" \t\n", *p))
			p++;
		if (!*p)
			return;
		q = p;
		if (strchr("<>|&;()", *p)) {
			if (strchr("<>", *p) && p[1] == '(') {
				q += 2;
			} else {
				while (*q == *p && q - p < 2)
					q++;
				if (*p != '(' && *p != ')' && *q && strchr("&|>-", *q) && strchr("<>", *p))
					q++;
				strv_push(out, xstrndup(p, q - p));
				p = q;
				continue;
			}
		}
		depth = q > p;
		for (quote = 0; *q; q++) {
			if (*q == '\\' && quote != '\'' && q[1]) {
				q++;
			} else if (quote) {
				if (*q == quote)
					quote = 0;
			} else if (*q == '\'' || *q == '"' || *q == '`') {
				quote = *q;
			} else if (*q == '$' && q[1] == '(') {
				depth++;
				q++;
			} else if (depth && *q == '(') {
				depth++;
			} else if (depth && *q == ')') {
				depth--;
			} else if (!depth && strchr(" \t\n<>|&;()", *q)) {
				break;
			}
		}
		strv_push(out, xstrndup(p, q - p));
		p = q;
	}
}

static char last_query[256], last_match[256];
static char *old_text, *new_text;

static int bad(const char *at, size_t n, const char *why)
{
	sherr("%.*s: %s\n", (int)n, at, why);
	return -1;
}

static const char *find_event(const char *p, const struct sbuf *sofar, char **out)
{
	const char *s = p + 1, *e = s;
	char *end;
	size_t n;
	long k;
	int i, inside;
	if (*s == '!') {
		e++;
		k = count - 1;
	} else if (*s == '#') {
		*out = xstrndup(sofar->s ? sofar->s : "", sofar->len);
		return s + 1;
	} else if (strchr(":$^*%", *s) && *s) {
		k = count - 1;
	} else if ((*s >= '0' && *s <= '9') || (*s == '-' && s[1] >= '0' && s[1] <= '9')) {
		k = strtol(s, &end, 10);
		e = end;
		k = k < 0 ? count + k : k - base;
	} else {
		inside = *s == '?';
		s += inside;
		for (e = s; *e && *e != '\n' && (inside ? *e != '?' : !strchr(" \t:;&|()<>\"'^$*%", *e)); e++)
			;
		n = e - s;
		if (inside && !n)
			n = strlen(s = last_query);
		else if (inside)
			snprintf(last_query, sizeof last_query, "%.*s", (int)n, s);
		for (k = count - 1; k >= 0 && n; k--) {
			const char *hit = inside ? hist[k].text : NULL;
			for (; hit && *hit && strncmp(hit, s, n); hit++)
				;
			if (inside ? *hit : !strncmp(hist[k].text, s, n)) {
				struct strv w = { 0 };
				split(hist[k].text, &w);
				for (i = 0; inside && i < w.n; i++)
					if (strstr(w.v[i], last_query)) {
						snprintf(last_match, sizeof last_match, "%s", w.v[i]);
						break;
					}
				strv_free(&w);
				break;
			}
		}
		if (!n)
			k = -1;
		if (inside && *e == '?')
			e++;
	}
	if (k < 0 || k >= count) {
		bad(p, e - p, "event not found");
		return NULL;
	}
	*out = xstrdup(hist[k].text);
	return e;
}

static const char *pick_words(const char *p, char **text)
{
	struct strv w = { 0 };
	struct sbuf b = { 0 };
	const char *s = p;
	char *e;
	long a = 0, z = 0;
	int i, last, colon = *s == ':';
	if (colon)
		s++;
	if (!*s || !(strchr("^$*%", *s) || (colon && ((*s >= '0' && *s <= '9') || (*s == '-' && s[1] != 0)))))
		return p;
	split(*text, &w);
	last = w.n - 1;
	if (*s == '%') {
		free(*text);
		*text = xstrdup(last_match);
		strv_free(&w);
		return s + 1;
	}
	if (*s == '*') {
		a = 1;
		z = last;
		s++;
		if (last < 1)
			a = z + 1;
	} else {
		if (*s == '^') {
			a = 1;
			s++;
		} else if (*s == '$') {
			a = last;
			s++;
		} else if (*s != '-') {
			a = strtol(s, &e, 10);
			s = e;
		}
		z = a;
		if (*s == '*') {
			z = last;
			if (a == last + 1)
				a = z + 1;
			s++;
		} else if (*s == '-') {
			s++;
			if (*s == '$') {
				z = last;
				s++;
			} else if (*s == '^') {
				z = 1;
				s++;
			} else if (*s >= '0' && *s <= '9') {
				z = strtol(s, &e, 10);
				s = e;
			} else {
				z = last - 1;
			}
		}
		if (a > last + 1 || z > last || a < 0 || (a > z && z != last)) {
			strv_free(&w);
			bad(p, s - p, "bad word specifier");
			return NULL;
		}
	}
	for (i = a; i <= z; i++) {
		if (i > a)
			sb_putc(&b, ' ');
		sb_puts(&b, w.v[i]);
	}
	strv_free(&w);
	free(*text);
	*text = sb_take(&b);
	return s;
}

static int replace_text(char **text, int all, int words)
{
	struct sbuf b = { 0 };
	size_t n = strlen(old_text);
	const char *p = *text, *r;
	int hits = 0, done = 0;
	while (*p) {
		if (words && strchr(" \t", *p))
			done = 0;
		if (!done && !strncmp(p, old_text, n)) {
			for (r = new_text; *r; r++) {
				if (*r == '\\' && r[1] == '&')
					sb_putc(&b, *++r);
				else if (*r == '&')
					sb_puts(&b, old_text);
				else
					sb_putc(&b, *r);
			}
			p += n;
			hits++;
			done = !all;
			continue;
		}
		sb_putc(&b, *p++);
	}
	free(*text);
	*text = sb_take(&b);
	return hits;
}

static const char *read_part(const char *p, char delim, char **out)
{
	struct sbuf b = { 0 };
	for (; *p && *p != delim && *p != '\n'; p++) {
		if (*p == '\\' && p[1] == delim)
			p++;
		sb_putc(&b, *p);
	}
	*out = sb_take(&b);
	return *p == delim ? p + 1 : p;
}

static void quote_text(char **text, int split_words)
{
	struct strv w = { 0 };
	struct sbuf b = { 0 };
	char *q;
	int i;
	if (split_words)
		split(*text, &w);
	else
		strv_push(&w, xstrdup(*text));
	for (i = 0; i < w.n; i++) {
		q = single_quote(w.v[i]);
		if (i)
			sb_putc(&b, ' ');
		sb_puts(&b, q);
		free(q);
	}
	strv_free(&w);
	free(*text);
	*text = sb_take(&b);
}

static const char *modify(const char *p, char **text, int *print)
{
	const char *start;
	char *c, *t, *from;
	int all, words;
	while (*p == ':') {
		start = p++;
		all = words = 0;
		for (; *p == 'g' || *p == 'a' || *p == 'G'; p++) {
			all |= *p != 'G';
			words |= *p == 'G';
		}
		t = *text;
		c = strrchr(t, '/');
		switch (*p) {
		case 'h':
			if (c)
				c[c == t] = 0;
			break;
		case 't':
			if (c)
				memmove(t, c + 1, strlen(c + 1) + 1);
			break;
		case 'r':
		case 'e':
			c = strrchr(c ? c : t, '.');
			if (c && *p == 'r')
				*c = 0;
			else if (c)
				memmove(t, c, strlen(c) + 1);
			break;
		case 'p': *print = 1; break;
		case 'q': quote_text(text, 0); break;
		case 'x': quote_text(text, 1); break;
		case 's':
		case '&':
			if (*p == 's') {
				char delim = p[1];
				if (!delim || delim == '\n')
					return bad(start, p + 1 - start, "substitution failed"), NULL;
				p = read_part(p + 2, delim, &from);
				if (*from) {
					free(old_text);
					old_text = from;
				} else {
					free(from);
				}
				free(new_text);
				p = read_part(p, delim, &new_text) - 1;
			}
			if (!old_text || !*old_text || !replace_text(text, all, words))
				return bad(start, p + 1 - start, "substitution failed"), NULL;
			break;
		default:
			return bad(start, p + (*p != 0) - start, "unrecognized history modifier"), NULL;
		}
		p++;
	}
	return p;
}

int history_expand(const char *line, char **out)
{
	struct sbuf b = { 0 };
	const char *p = line, *q;
	char *text, quote = 0, *quick = NULL;
	int hits = 0, print = 0;
	if (*p == '^' && p[1] && p[1] != '\n') {
		struct sbuf s = { 0 };
		const char *e = strchr(p + 1, '^');
		sb_puts(&s, "!!:s");
		sb_puts(&s, p);
		if (e && (e = strchr(e + 1, '^')) && !strchr("\n:", e[1])) {
			s.len = 4 + (e + 1 - p);
			quick = NULL;
			sb_puts(&s, e + 1);
		}
		p = quick = sb_take(&s);
	}
	for (; *p; p++) {
		if (*p == '\\' && quote != '\'' && p[1]) {
			sb_put(&b, p++, 1);
			sb_putc(&b, *p);
			continue;
		}
		if (quote == '\'') {
			if (*p == '\'')
				quote = 0;
		} else if (*p == '\'' && !quote) {
			quote = '\'';
		} else if (*p == '"') {
			quote = quote ? 0 : '"';
		} else if (*p == '#' && !quote && (!b.len || strchr(" \t\n;&|", b.s[b.len - 1]))) {
			while (*p && *p != '\n')
				sb_putc(&b, *p++);
			if (!*p)
				break;
		} else if (*p == '!' && p[1] && !strchr(" \t\n=(", p[1]) && !(quote && p[1] == '"') &&
			   !(b.len && strchr("[$", b.s[b.len - 1])) && !(b.len > 1 && !strncmp(b.s + b.len - 2, "${", 2))) {
			text = NULL;
			q = find_event(p, &b, &text);
			if (q)
				q = pick_words(q, &text);
			if (q)
				q = modify(q, &text, &print);
			if (!q) {
				free(text);
				free(b.s);
				free(quick);
				return -1;
			}
			sb_puts(&b, text);
			free(text);
			hits++;
			p = q - 1;
			continue;
		}
		sb_putc(&b, *p);
	}
	free(quick);
	*out = sb_take(&b);
	return print ? 2 : hits > 0;
}

static int fc_pick(const char *s, int def, int top, int *out)
{
	char *e;
	long n;
	int k;
	if (!s) {
		*out = def;
		return 0;
	}
	n = strtol(s, &e, 10);
	if (e != s && !*e) {
		n = n < 0 ? top + n : n == 0 ? top - 1 : n - base;
		*out = n < 0 ? 0 : n >= top ? top - 1 : n;
		return 0;
	}
	for (k = top - 1; k >= 0; k--)
		if (!strncmp(hist[k].text, s, strlen(s))) {
			*out = k;
			return 0;
		}
	sherr("fc: no command found\n");
	return -1;
}

static int rerun(char *text)
{
	int st;
	size_t n = strlen(text);
	while (n && text[n - 1] == '\n')
		text[--n] = 0;
	if (!n)
		return 0;
	dprintf(2, "%s\n", text);
	history_add(text);
	run_source(text, NULL);
	st = status;
	return st;
}

char *history_last_word(int i)
{
	struct strv w = { 0 };
	char *r;
	split(hist[i].text, &w);
	r = xstrdup(w.n ? w.v[w.n - 1] : "");
	strv_free(&w);
	return r;
}

char *history_edit(const char *ed, const char *text)
{
	struct sbuf cmd = { 0 };
	char path[] = "/tmp/bsh-fc.XXXXXX", *out = NULL;
	int fd = mkstemp(path), bad;
	if (fd < 0) {
		sherr("%s: %s\n", path, strerror(errno));
		status = 1;
		return NULL;
	}
	bad = write_all(fd, text, strlen(text)) < 0 || write_all(fd, "\n", 1) < 0;
	close(fd);
	if (!ed)
		ed = var_get("FCEDIT");
	if (!ed || !*ed)
		ed = var_get("EDITOR");
	sb_puts(&cmd, ed && *ed ? ed : "bedit");
	sb_putc(&cmd, ' ');
	sb_puts(&cmd, path);
	if (bad) {
		status = 1;
	} else {
		run_source(cmd.s, NULL);
		if (!status && read_file(path, &out) < 0)
			out = NULL;
	}
	unlink(path);
	free(cmd.s);
	return out;
}

static int fc_edit(const char *ed, int a, int b, int reverse)
{
	struct sbuf t = { 0 };
	char *out;
	int k, st = status;
	for (k = reverse ? b : a; k >= a && k <= b; k += reverse ? -1 : 1) {
		if (t.len)
			sb_putc(&t, '\n');
		sb_puts(&t, hist[k].text);
	}
	out = history_edit(ed, t.s);
	free(t.s);
	if (!out)
		return status ? status : 1;
	status = st;
	st = rerun(out);
	free(out);
	return st;
}

int b_fc(int argc, char **argv)
{
	const char *ed = NULL, *c;
	char *eq, *text;
	int i, k, a, b, list = 0, bare = 0, reverse = 0, again = 0, top = count, typed;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] && !(argv[i][1] >= '0' && argv[i][1] <= '9'); i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'l') {
				list = 1;
			} else if (*c == 'n') {
				bare = 1;
			} else if (*c == 'r') {
				reverse = 1;
			} else if (*c == 's') {
				again = 1;
			} else if (*c == 'e') {
				ed = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : NULL;
				if (!ed) {
					sherr("fc: -e: option requires an argument\n");
					return 2;
				}
				break;
			} else {
				sherr("fc: -%c: invalid option\n", *c);
				return 2;
			}
		}
	}
	typed = history_typed && count && cmd_seq == history_typed;
	top -= typed;
	if (ed && !strcmp(ed, "-"))
		again = 1;
	if (!top) {
		if (!list)
			sherr("fc: no command found\n");
		return !list;
	}
	if (again) {
		int subs = i;
		while (i < argc && (eq = strchr(argv[i], '=')) && eq > argv[i])
			i++;
		if (fc_pick(i < argc ? argv[i] : NULL, top - 1, top, &k) < 0)
			return 1;
		text = xstrdup(hist[k].text);
		for (; subs < i; subs++) {
			eq = strchr(argv[subs], '=');
			free(old_text);
			free(new_text);
			old_text = xstrndup(argv[subs], eq - argv[subs]);
			new_text = xstrdup(eq + 1);
			replace_text(&text, 1, 0);
		}
		if (typed)
			drop(count - 1, 1);
		history_typed = 0;
		k = rerun(text);
		free(text);
		return k;
	}
	if (fc_pick(i < argc ? argv[i] : NULL, list ? (top > 16 ? top - 16 : 0) : top - 1, top, &a) < 0 ||
	    fc_pick(i + 1 < argc ? argv[i + 1] : NULL, list ? top - 1 : a, top, &b) < 0)
		return 1;
	if (b < a) {
		k = a;
		a = b;
		b = k;
		reverse = !reverse;
	}
	if (!list) {
		if (typed)
			drop(count - 1, 1);
		history_typed = 0;
		return fc_edit(ed, a, b, reverse);
	}
	for (k = reverse ? b : a; k >= a && k <= b; k += reverse ? -1 : 1)
		if (bare)
			printf("\t %s\n", hist[k].text);
		else
			printf("%d\t %s\n", base + k, hist[k].text);
	return 0;
}
