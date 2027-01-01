#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SQUARE(n) ((long long)(n) * (n))
#define LINE_COST SQUARE(70)
#define NOBREAK_COST SQUARE(600)
#define SENTENCE_BONUS SQUARE(50)
#define PUNCT_BONUS SQUARE(40)
#define PAREN_BONUS SQUARE(40)

struct word {
	size_t text;
	size_t bytes;
	int length, space;
	int paren, period, punct, final;
	long long cost;
	int line;
	long next;
};

static struct word *word;
static long words, wcap;
static char *text;
static size_t used, tcap;
static int crown, tagged, split, uniform, tabs;
static int width = 75, goal;
static const char *prefix = "";
static int prefix_len, prefix_full, prefix_lead;
static int column, out, first, other, indent, next_indent;

static void *need(void *p)
{
	if (!p) {
		fprintf(stderr, "fmt: out of memory\n");
		exit(1);
	}
	return p;
}

static void blank(int n)
{
	int target = out + n, tab = target / 8 * 8;
	if (tabs && out + 1 < tab)
		for (; out < tab; out = (out / 8 + 1) * 8)
			putchar('\t');
	for (; out < target; out++)
		putchar(' ');
}

static int skip(FILE *f, int c)
{
	for (;; c = getc(f))
		if (c == ' ') {
			column++;
		} else if (c == '\t') {
			tabs = 1;
			column = (column / 8 + 1) * 8;
		} else {
			return c;
		}
}

static int line_start(FILE *f)
{
	int c;
	column = 0;
	c = skip(f, getc(f));
	if (!prefix_len) {
		next_indent = prefix_lead < column ? prefix_lead : column;
		return c;
	}
	next_indent = column;
	for (int i = 0; i < prefix_len; i++) {
		if (c != (unsigned char)prefix[i])
			return c;
		column++;
		c = getc(f);
	}
	return skip(f, c);
}

static int copy_rest(FILE *f, int c)
{
	out = 0;
	if (column > next_indent || (c != '\n' && c != EOF)) {
		blank(next_indent);
		for (int i = 0; i < prefix_len && out < column; i++, out++)
			putchar(prefix[i]);
		if (c != '\n' && c != EOF)
			blank(column - out);
		if (c == EOF && column >= next_indent + prefix_len)
			putchar('\n');
	}
	for (; c != '\n' && c != EOF; c = getc(f))
		putchar(c);
	return c;
}

static int same(int c)
{
	return next_indent == indent && column >= next_indent + prefix_full && c != '\n' && c != EOF;
}

static int read_line(FILE *f, int c)
{
	do {
		struct word *w;
		char *s;
		size_t end;
		int from;
		if (words + 1 >= wcap)
			word = need(realloc(word, (wcap = wcap * 2 + 256) * sizeof *word));
		w = &word[words++];
		memset(w, 0, sizeof *w);
		w->text = used;
		do {
			if (used == tcap)
				text = need(realloc(text, tcap = tcap * 2 + 4096));
			text[used++] = c;
			w->length += (c & 0xc0) != 0x80;
			c = getc(f);
		} while (c != EOF && !isspace(c));
		w->bytes = used - w->text;
		s = text + w->text;
		end = w->bytes - 1;
		w->paren = *s && strchr("(['`\"", *s);
		w->punct = ispunct((unsigned char)s[end]);
		while (end && s[end] && strchr(")]'\"", s[end]))
			end--;
		w->period = s[end] && strchr(".?!", s[end]);
		from = column += w->length;
		c = skip(f, c);
		w->space = column - from;
		w->final = c == EOF || (w->period && (c == '\n' || w->space > 1));
		if (c == '\n' || c == EOF || uniform)
			w->space = w->final ? 2 : 1;
	} while (c != '\n' && c != EOF);
	return line_start(f);
}

static long long base_cost(long i)
{
	struct word *w = &word[i];
	long long cost = LINE_COST;
	if (i > 0) {
		if (w[-1].period)
			cost += w[-1].final ? -SENTENCE_BONUS : NOBREAK_COST;
		else if (w[-1].punct)
			cost -= PUNCT_BONUS;
		else if (i > 1 && w[-2].final)
			cost += SQUARE(200) / (w[-1].length + 2);
	}
	if (w->paren)
		cost -= PAREN_BONUS;
	else if (w->final)
		cost += SQUARE(150) / (w->length + 2);
	return cost;
}

static void arrange(void)
{
	word[words].cost = 0;
	for (long i = words - 1; i >= 0; i--) {
		long long best = LLONG_MAX;
		long w = i;
		int len = (i ? other : first) + word[i].length;
		for (;;) {
			long long cost = 0;
			w++;
			if (w < words) {
				cost = SQUARE((goal - len) * 10LL);
				if (word[w].next != words)
					cost += SQUARE((len - word[w].line) * 10LL) / 2;
				cost += word[w].cost;
			}
			if (cost < best) {
				best = cost;
				word[i].next = w;
				word[i].line = len;
			}
			if (w == words)
				break;
			len += word[w - 1].space + word[w].length;
			if (len > width)
				break;
		}
		word[i].cost = best + base_cost(i);
	}
}

static void print(void)
{
	for (long i = 0; i < words;) {
		long end = word[i].next;
		int from = i ? other : first;
		out = 0;
		blank(indent);
		fwrite(prefix, 1, prefix_len, stdout);
		out += prefix_len;
		blank(from - out);
		for (; i < end; i++) {
			fwrite(text + word[i].text, 1, word[i].bytes, stdout);
			out += word[i].length;
			if (i + 1 < end)
				blank(word[i].space);
		}
		putchar('\n');
	}
}

static void format(FILE *f)
{
	int c;
	tabs = 0;
	other = 0;
	c = line_start(f);
	for (;;) {
		while (c == '\n' || c == EOF || next_indent < prefix_lead || column < next_indent + prefix_full) {
			c = copy_rest(f, c);
			if (c == EOF)
				return;
			putchar('\n');
			c = line_start(f);
		}
		indent = next_indent;
		first = column;
		words = used = 0;
		c = read_line(f, c);
		if (split)
			other = first;
		else if (crown)
			other = same(c) ? column : first;
		else if (tagged)
			other = same(c) && column != first ? column : other != first ? other : first ? 0 : 3;
		else
			other = first;
		if (!split && !(tagged && !crown && column == first))
			while (same(c) && column == other)
				c = read_line(f, c);
		word[words - 1].period = word[words - 1].final = 1;
		arrange();
		print();
	}
}

static int number(const char *s)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (!isdigit((unsigned char)*s) || *end || n > 2500) {
		fprintf(stderr, "fmt: invalid width: '%s'\n", s);
		exit(1);
	}
	return n;
}

int main(int argc, char **argv)
{
	int c, set = 0, status = 0;
	goal = -1;
	if (argc > 1 && argv[1][0] == '-' && isdigit((unsigned char)argv[1][1])) {
		width = number(argv[1] + 1);
		set = 1;
		argv[1] = argv[0];
		argv++;
		argc--;
	}
	while ((c = getopt(argc, argv, "cg:p:stuw:")) != -1)
		switch (c) {
		case 'c': crown = 1; break;
		case 'g': goal = number(optarg); break;
		case 'p': prefix = optarg; break;
		case 's': split = 1; break;
		case 't': tagged = 1; break;
		case 'u': uniform = 1; break;
		case 'w': width = number(optarg); set = 1; break;
		default:
			fprintf(stderr, "usage: fmt [-WIDTH] [-cstu] [-g GOAL] [-p PREFIX] [-w WIDTH] [FILE...]\n");
			return 1;
		}
	if (goal >= 0 && !set)
		width = goal + 10;
	if (goal < 0)
		goal = width * 187 / 200;
	if (goal > width) {
		fprintf(stderr, "fmt: the goal is wider than the width\n");
		return 1;
	}
	for (; *prefix == ' '; prefix++)
		prefix_lead++;
	prefix_len = prefix_full = strlen(prefix);
	while (prefix_len && prefix[prefix_len - 1] == ' ')
		prefix_len--;
	if (optind == argc)
		argv[--optind] = "-";
	for (; optind < argc; optind++) {
		FILE *f = strcmp(argv[optind], "-") ? fopen(argv[optind], "r") : stdin;
		if (f)
			format(f);
		if (!f || ferror(f)) {
			fprintf(stderr, "fmt: ");
			perror(argv[optind]);
			status = 1;
		}
		if (f && f != stdin)
			fclose(f);
	}
	return status;
}
