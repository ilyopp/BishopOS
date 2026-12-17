#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct line {
	char *text;
	char **field;
	long fields;
};

struct input {
	FILE *f;
	const char *name;
	long key, number;
	struct line next, *group;
	long count, cap;
	int more;
	long backward, unsorted;
};

static struct input in[2];
static int sep = -1, fold, unpaired[2], paired = 1, missed;
static const char *filler;
static struct { int file; long field; } *out;
static long outs;

static void *need(void *p)
{
	if (!p) {
		fprintf(stderr, "join: out of memory\n");
		exit(1);
	}
	return p;
}

static void split(struct line *l)
{
	char *p = l->text;
	long cap = 0;
	l->fields = 0;
	l->field = NULL;
	if (sep < 0)
		while (*p == ' ' || *p == '\t')
			p++;
	if (!*p)
		return;
	for (;;) {
		if (l->fields == cap)
			l->field = need(realloc(l->field, (cap = cap * 2 + 8) * sizeof *l->field));
		l->field[l->fields++] = p;
		if (sep >= 0) {
			if (!(p = strchr(p, sep)))
				return;
			*p++ = 0;
			continue;
		}
		p += strcspn(p, " \t");
		if (!*p)
			return;
		*p++ = 0;
		p += strspn(p, " \t");
		if (!*p)
			return;
	}
}

static const char *get(struct line *l, long n)
{
	return n < l->fields ? l->field[n] : "";
}

static int compare(const char *a, const char *b)
{
	return fold ? strcasecmp(a, b) : strcmp(a, b);
}

static void drop(struct line *l)
{
	free(l->text);
	free(l->field);
}

static void advance(struct input *s)
{
	char *text = NULL;
	size_t cap = 0;
	ssize_t n = getline(&text, &cap, s->f);
	if (n < 0) {
		if (ferror(s->f)) {
			fprintf(stderr, "join: ");
			perror(s->name);
			exit(1);
		}
		free(text);
		s->more = 0;
		return;
	}
	if (n && text[n - 1] == '\n')
		text[n - 1] = 0;
	s->next.text = text;
	split(&s->next);
	s->more = 1;
	s->number++;
}

static void fill(struct input *s)
{
	if (missed && !s->unsorted)
		s->unsorted = s->backward;
	s->backward = 0;
	for (long i = 0; i < s->count; i++)
		drop(&s->group[i]);
	s->count = 0;
	while (s->more) {
		int c = s->count ? compare(get(&s->group[0], s->key), get(&s->next, s->key)) : 0;
		if (c > 0)
			s->backward = s->number;
		if (c)
			break;
		if (s->count == s->cap)
			s->group = need(realloc(s->group, (s->cap = s->cap * 2 + 4) * sizeof *s->group));
		s->group[s->count++] = s->next;
		advance(s);
	}
}

static void field(const char *s, int first)
{
	if (!first)
		putchar(sep < 0 ? ' ' : sep);
	fputs(!*s && filler ? filler : s, stdout);
}

static void show(struct line *a, struct line *b)
{
	struct line *l[2] = { a, b };
	const char *key = a ? get(a, in[0].key) : get(b, in[1].key);
	if (outs) {
		for (long i = 0; i < outs; i++) {
			struct line *s = out[i].file ? l[out[i].file - 1] : NULL;
			field(!out[i].file ? key : s ? get(s, out[i].field) : "", !i);
		}
	} else {
		field(key, 1);
		for (int k = 0; k < 2; k++)
			for (long i = 0; l[k] && i < l[k]->fields; i++)
				if (i != in[k].key)
					field(l[k]->field[i], 0);
	}
	putchar('\n');
}

static void alone(int k)
{
	if (unpaired[k])
		for (long i = 0; i < in[k].count; i++)
			show(k ? NULL : &in[k].group[i], k ? &in[k].group[i] : NULL);
	if (in[!k].count && in[k].count > 1)
		missed = 1;
	fill(&in[k]);
	if (in[!k].count)
		missed = 1;
}

static long number(const char *s)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (!isdigit((unsigned char)*s) || *end || n < 1) {
		fprintf(stderr, "join: invalid field number: '%s'\n", s);
		exit(1);
	}
	return n - 1;
}

static int side(const char *s)
{
	if ((*s != '1' && *s != '2') || s[1]) {
		fprintf(stderr, "join: invalid file number: '%s'\n", s);
		exit(1);
	}
	return *s - '1';
}

static void layout(char *s)
{
	for (s = strtok(s, ", \t"); s; s = strtok(NULL, ", \t")) {
		out = need(realloc(out, (outs + 1) * sizeof *out));
		if (!strcmp(s, "0")) {
			out[outs].file = 0;
		} else if ((*s == '1' || *s == '2') && s[1] == '.') {
			out[outs].file = *s - '0';
			out[outs].field = number(s + 2);
		} else {
			fprintf(stderr, "join: invalid field specifier: '%s'\n", s);
			exit(1);
		}
		outs++;
	}
}

int main(int argc, char **argv)
{
	int c, status = 0;
	while ((c = getopt(argc, argv, "a:e:i1:2:j:o:t:v:")) != -1)
		switch (c) {
		case 'a':
		case 'v':
			paired &= c == 'a';
			unpaired[side(optarg)] = 1;
			break;
		case 'e':
			filler = optarg;
			break;
		case 'i':
			fold = 1;
			break;
		case '1':
			in[0].key = number(optarg);
			break;
		case '2':
			in[1].key = number(optarg);
			break;
		case 'j':
			in[0].key = in[1].key = number(optarg);
			break;
		case 'o':
			layout(optarg);
			break;
		case 't':
			if (!*optarg || optarg[1]) {
				fprintf(stderr, "join: the separator must be one character\n");
				return 1;
			}
			sep = (unsigned char)*optarg;
			break;
		default:
			goto usage;
		}
	if (argc - optind != 2)
		goto usage;
	if (!strcmp(argv[optind], "-") && !strcmp(argv[optind + 1], "-")) {
		fprintf(stderr, "join: both files cannot be standard input\n");
		return 1;
	}
	for (int k = 0; k < 2; k++) {
		in[k].name = argv[optind + k];
		in[k].f = strcmp(in[k].name, "-") ? fopen(in[k].name, "r") : stdin;
		if (!in[k].f) {
			fprintf(stderr, "join: ");
			perror(in[k].name);
			return 1;
		}
		advance(&in[k]);
		fill(&in[k]);
	}
	while (in[0].count || in[1].count) {
		c = !in[0].count ? 1 : !in[1].count ? -1 :
			compare(get(&in[0].group[0], in[0].key), get(&in[1].group[0], in[1].key));
		if (c) {
			alone(c > 0);
			continue;
		}
		for (long i = 0; paired && i < in[0].count; i++)
			for (long j = 0; j < in[1].count; j++)
				show(&in[0].group[i], &in[1].group[j]);
		fill(&in[0]);
		fill(&in[1]);
	}
	for (int k = 0; k < 2; k++)
		if (in[k].unsorted) {
			fflush(stdout);
			fprintf(stderr, "join: %s:%ld: is not sorted\n", in[k].name, in[k].unsorted);
			status = 1;
		}
	return status;
usage:
	fprintf(stderr, "usage: join [-i] [-a N] [-v N] [-e TEXT] [-1 FIELD] [-2 FIELD] [-j FIELD] [-o LIST] [-t CHAR] FILE1 FILE2\n");
	return 1;
}
