#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct edge {
	long to;
	struct edge *next;
};

static char **name;
static long count;
static struct edge **succ;
static long *before, *queue, *back;

static void *need(void *p)
{
	if (!p) {
		fprintf(stderr, "tsort: out of memory\n");
		exit(1);
	}
	return p;
}

static int order(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static long find(const char *s)
{
	long lo = 0, hi = count - 1;
	while (lo < hi) {
		long mid = lo + (hi - lo) / 2;
		if (strcmp(name[mid], s) < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

static long break_loop(void)
{
	long last = -1;
	for (long i = 0;; i = (i + 1) % count) {
		struct edge **p = &succ[i];
		long n, cut;
		if (!before[i])
			continue;
		if (last < 0) {
			last = i;
			continue;
		}
		while (*p && (*p)->to != last)
			p = &(*p)->next;
		if (!*p)
			continue;
		if (back[i] < 0) {
			back[i] = last;
			last = i;
			continue;
		}
		for (n = last; n != i; n = back[n])
			fprintf(stderr, "tsort: %s\n", name[n]);
		fprintf(stderr, "tsort: %s\n", name[i]);
		cut = (*p)->to;
		*p = (*p)->next;
		before[cut]--;
		for (n = 0; n < count; n++)
			back[n] = -1;
		return cut;
	}
}

int main(int argc, char **argv)
{
	const char *file = "-";
	char **word = NULL, *buf = NULL;
	size_t len = 0, cap = 0, got;
	long words = 0, wcap = 0, head = 0, tail = 0;
	int i = 1, status = 0;
	FILE *f = stdin;
	if (i < argc && !strcmp(argv[i], "--"))
		i++;
	else if (i < argc && argv[i][0] == '-' && argv[i][1])
		goto usage;
	if (argc - i > 1)
		goto usage;
	if (i < argc)
		file = argv[i];
	if (strcmp(file, "-") && !(f = fopen(file, "r"))) {
		fprintf(stderr, "tsort: ");
		perror(file);
		return 1;
	}
	do {
		if (cap - len < 4096)
			buf = need(realloc(buf, cap = cap * 2 + 8192));
		got = fread(buf + len, 1, cap - len - 1, f);
		len += got;
	} while (got);
	if (ferror(f)) {
		fprintf(stderr, "tsort: ");
		perror(file);
		return 1;
	}
	buf[len] = 0;
	for (char *p = buf, *end = buf + len; p < end;) {
		if (!*p || isspace((unsigned char)*p)) {
			p++;
			continue;
		}
		if (words == wcap)
			word = need(realloc(word, (wcap = wcap * 2 + 256) * sizeof *word));
		word[words++] = p;
		while (p < end && *p && !isspace((unsigned char)*p))
			p++;
		*p++ = 0;
	}
	if (words & 1) {
		fprintf(stderr, "tsort: %s: input contains an odd number of tokens\n", file);
		return 1;
	}
	if (!words)
		return 0;
	name = need(malloc(words * sizeof *name));
	memcpy(name, word, words * sizeof *name);
	qsort(name, words, sizeof *name, order);
	for (long j = 0; j < words; j++)
		if (!count || strcmp(name[count - 1], name[j]))
			name[count++] = name[j];
	succ = need(calloc(count, sizeof *succ));
	before = need(calloc(count, sizeof *before));
	queue = need(calloc(count, sizeof *queue));
	back = need(malloc(count * sizeof *back));
	memset(back, -1, count * sizeof *back);
	for (long j = 0; j < words; j += 2) {
		long a = find(word[j]), b = find(word[j + 1]);
		struct edge *e;
		if (a == b)
			continue;
		e = need(malloc(sizeof *e));
		e->to = b;
		e->next = succ[a];
		succ[a] = e;
		before[b]++;
	}
	for (long j = 0; j < count; j++)
		if (!before[j])
			queue[tail++] = j;
	for (;;) {
		for (; head < tail; head++) {
			long n = queue[head];
			puts(name[n]);
			for (struct edge *e = succ[n]; e; e = e->next)
				if (!--before[e->to])
					queue[tail++] = e->to;
		}
		if (tail == count)
			break;
		fflush(stdout);
		fprintf(stderr, "tsort: %s: input contains a loop:\n", file);
		status = 1;
		long n = break_loop();
		if (!before[n])
			queue[tail++] = n;
	}
	return status;
usage:
	fprintf(stderr, "usage: tsort [FILE]\n");
	return 1;
}
