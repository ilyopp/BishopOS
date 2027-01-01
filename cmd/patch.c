#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct text {
	char *p;
	size_t n;
};

struct lines {
	struct text *v;
	long n, cap;
};

struct side {
	long start, count;
	struct lines l;
};

struct hunk {
	struct side s[2];
	struct lines body;
	long before, after;
};

static struct lines patch, input, result, rejects;
static long at, frozen, in_offset, out_offset;
static int strip = -1, reverse, quiet, dry, backup, remove_empty, loose;
static long max_fuzz = 2;
static const char *output;

static void fatal(const char *fmt, ...)
{
	va_list ap;
	fflush(stdout);
	fprintf(stderr, "patch: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(2);
}

static void *need(void *p)
{
	if (!p)
		fatal("out of memory");
	return p;
}

static void say(const char *fmt, ...)
{
	va_list ap;
	if (quiet)
		return;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

static void add(struct lines *l, char *p, size_t n)
{
	if (l->n == l->cap)
		l->v = need(realloc(l->v, (l->cap = l->cap * 2 + 64) * sizeof *l->v));
	l->v[l->n].p = p;
	l->v[l->n++].n = n;
}

static char *load(FILE *f, const char *name, struct lines *l)
{
	char *buf = NULL;
	size_t len = 0, cap = 0, got;
	do {
		if (cap - len < 4096)
			buf = need(realloc(buf, cap = cap * 2 + 8192));
		got = fread(buf + len, 1, cap - len, f);
		len += got;
	} while (got);
	if (ferror(f))
		fatal("%s: %s", name, strerror(errno));
	l->n = 0;
	for (char *p = buf, *end = buf + len; p < end;) {
		char *q = memchr(p, '\n', end - p);
		q = q ? q + 1 : end;
		add(l, p, q - p);
		p = q;
	}
	return buf;
}

static int starts(long i, const char *s)
{
	size_t n = strlen(s);
	return i < patch.n && patch.v[i].n >= n && !memcmp(patch.v[i].p, s, n);
}

static char *copy(const char *p, size_t n)
{
	char *s = need(malloc(n + 1));
	memcpy(s, p, n);
	s[n] = 0;
	return s;
}

static char *header_name(long i, int *absent)
{
	char *s = copy(patch.v[i].p + 4, patch.v[i].n - 4), *e;
	s[strcspn(s, "\r\n")] = 0;
	if (*s == '"')
		fatal("quoted file names are not supported: %s", s);
	*absent = 0;
	if ((e = strchr(s, '\t'))) {
		*e++ = 0;
		*absent = !strncmp(e, "1970-01-01 00:00:00", 19);
	}
	if (!strcmp(s, "/dev/null"))
		*absent = 1;
	return s;
}

static char *stripped(char *s)
{
	char *p = s;
	if (!strcmp(s, "/dev/null"))
		return NULL;
	if (strip < 0)
		return (p = strrchr(s, '/')) ? p + 1 : s;
	for (int i = 0; i < strip; i++) {
		if (!(p = strchr(p, '/')))
			return NULL;
		while (*p == '/')
			p++;
	}
	return *p ? p : NULL;
}

static int safe(const char *name)
{
	char *s = copy(name, strlen(name));
	struct stat st;
	int ok = *s != '/';
	for (char *p = s; ok && *p;) {
		size_t n = strcspn(p, "/");
		char c = p[n];
		if (n == 2 && !memcmp(p, "..", 2))
			ok = 0;
		p[n] = 0;
		if (ok && n && !lstat(s, &st) && S_ISLNK(st.st_mode))
			ok = 0;
		p[n] = c;
		p += n + (c != 0);
	}
	free(s);
	return ok;
}

static int parts(const char *s)
{
	int n = 0;
	for (; *s; s++)
		n += *s == '/';
	return n;
}

static char *choose(char *a, char *b)
{
	struct stat st;
	int ea, eb;
	size_t la, lb;
	if (!a || !b)
		return a ? a : b;
	ea = !lstat(a, &st);
	eb = !lstat(b, &st);
	if (ea != eb)
		return ea ? a : b;
	if (!ea)
		return b;
	if (parts(a) != parts(b))
		return parts(a) < parts(b) ? a : b;
	la = strlen(strrchr(a, '/') ? strrchr(a, '/') : a);
	lb = strlen(strrchr(b, '/') ? strrchr(b, '/') : b);
	if (la != lb)
		return la < lb ? a : b;
	return strlen(b) < strlen(a) ? b : a;
}

static void bad(void)
{
	fatal("malformed patch at line %ld", at + 1);
}

static char *range(char *p, char mark, struct side *s)
{
	if (*p++ != mark || !isdigit((unsigned char)*p))
		bad();
	s->start = strtol(p, &p, 10);
	s->count = 1;
	if (*p == ',') {
		if (!isdigit((unsigned char)*++p))
			bad();
		s->count = strtol(p, &p, 10);
	}
	if (s->start > INT_MAX || s->count > INT_MAX)
		bad();
	s->l.n = 0;
	return p;
}

static void read_hunk(struct hunk *h)
{
	char *head = copy(patch.v[at].p, patch.v[at].n), *p = head + 3;
	struct side *o = &h->s[0], *n = &h->s[1], t;
	int last = 0;
	p = range(p, '-', o);
	if (*p++ != ' ')
		bad();
	p = range(p, '+', n);
	if (strncmp(p, " @@", 3))
		bad();
	free(head);
	h->body.n = 0;
	at++;
	while (o->l.n < o->count || n->l.n < n->count || starts(at, "\\")) {
		struct text l;
		char c;
		if (at >= patch.n)
			bad();
		l = patch.v[at];
		c = *l.p;
		if (c == '\\') {
			struct text *v = h->body.n ? &h->body.v[h->body.n - 1] : NULL;
			if (!v || v->p[v->n - 1] != '\n')
				bad();
			v->n--;
			if (last != '+')
				o->l.v[o->l.n - 1].n--;
			if (last != '-')
				n->l.v[n->l.n - 1].n--;
			at++;
			continue;
		}
		if (c == '\n') {
			char *blank = copy(" \n", 2);
			l.p = blank;
			l.n = 2;
			c = ' ';
		}
		if (c != ' ' && c != '-' && c != '+')
			bad();
		if (c != '+')
			add(&o->l, l.p + 1, l.n - 1);
		if (c != '-')
			add(&n->l, l.p + 1, l.n - 1);
		if (o->l.n > o->count || n->l.n > n->count)
			bad();
		add(&h->body, l.p, l.n);
		last = c;
		at++;
	}
	if (reverse) {
		t = *o;
		*o = *n;
		*n = t;
	}
	for (h->before = 0; h->before < h->body.n && *h->body.v[h->before].p == ' ';)
		h->before++;
	for (h->after = 0; h->after < h->body.n - h->before && *h->body.v[h->body.n - 1 - h->after].p == ' ';)
		h->after++;
}

static int equal(struct text a, struct text b)
{
	size_t i = 0, j = 0;
	if (!loose)
		return a.n == b.n && !memcmp(a.p, b.p, a.n);
	for (;;) {
		int sa = i < a.n && isspace((unsigned char)a.p[i]);
		int sb = j < b.n && isspace((unsigned char)b.p[j]);
		while (i < a.n && isspace((unsigned char)a.p[i]))
			i++;
		while (j < b.n && isspace((unsigned char)b.p[j]))
			j++;
		if (i == a.n || j == b.n)
			return i == a.n && j == b.n;
		if (sa != sb || a.p[i++] != b.p[j++])
			return 0;
	}
}

static int match(struct side *s, long where, long head, long tail)
{
	if (where + head < frozen || where + s->l.n - tail > input.n)
		return 0;
	for (long i = head; i < s->l.n - tail; i++)
		if (!equal(input.v[where + i], s->l.v[i]))
			return 0;
	return 1;
}

static long locate(struct hunk *h, struct side *s, long fuzz)
{
	long most = h->before > h->after ? h->before : h->after;
	long head = fuzz + h->before - most, tail = fuzz + h->after - most;
	long guess = s->start - (s->l.n > 0) + in_offset, reach;
	if (!s->l.n)
		return guess > input.n ? input.n : guess < frozen ? frozen : guess;
	if (head < 0 && s->start <= 1)
		return match(s, 0, 0, tail < 0 ? 0 : tail) &&
			(tail >= 0 || s->l.n == input.n) ? 0 : -1;
	if (head < 0)
		head = 0;
	if (tail < 0) {
		long where = input.n - s->l.n;
		return where >= 0 && match(s, where, head, 0) ? where : -1;
	}
	reach = input.n + (guess < 0 ? -guess : guess);
	if (guess > input.n)
		guess = input.n;
	for (long i = 0; i <= reach; i++) {
		if (guess + i + head >= 0 && match(s, guess + i, head, tail))
			return guess + i;
		if (guess - i + head >= 0 && match(s, guess - i, head, tail))
			return guess - i;
		if (guess + i > input.n && guess - i + head < frozen)
			break;
	}
	return -1;
}

static void apply(struct hunk *h, long where, long fuzz)
{
	long most = h->before > h->after ? h->before : h->after;
	long head = fuzz + h->before - most, tail = fuzz + h->after - most;
	long from = where;
	if (head < 0)
		head = 0;
	if (tail < 0)
		tail = 0;
	while (frozen < where + head) {
		add(&result, input.v[frozen].p, input.v[frozen].n);
		frozen++;
	}
	from += head;
	for (long i = head; i < h->body.n - tail; i++) {
		struct text l = h->body.v[i];
		char c = *l.p;
		if (c == ' ') {
			add(&result, input.v[from].p, input.v[from].n);
			from++;
		} else if ((c == '-') != reverse) {
			from++;
		} else {
			add(&result, l.p + 1, l.n - 1);
		}
	}
	frozen = from;
}

static void reject(struct hunk *h)
{
	char head[128];
	struct side *o = &h->s[0], *n = &h->s[1];
	int len = snprintf(head, sizeof head, "@@ -%ld", o->start + out_offset);
	if (o->count != 1)
		len += snprintf(head + len, sizeof head - len, ",%ld", o->count);
	len += snprintf(head + len, sizeof head - len, " +%ld", n->start + out_offset);
	if (n->count != 1)
		len += snprintf(head + len, sizeof head - len, ",%ld", n->count);
	len += snprintf(head + len, sizeof head - len, " @@\n");
	add(&rejects, copy(head, len), len);
	for (long i = 0; i < h->body.n; i++) {
		struct text l = h->body.v[i];
		char *s = copy(l.p, l.n);
		if (reverse && *s != ' ')
			*s = *s == '-' ? '+' : '-';
		add(&rejects, s, l.n);
		if (s[l.n - 1] != '\n')
			add(&rejects, "\n\\ No newline at end of file\n", 29);
	}
}

static void parents(const char *name)
{
	char *s = copy(name, strlen(name));
	for (char *p = s + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			if (mkdir(s, 0777) && errno != EEXIST)
				fatal("%s: %s", s, strerror(errno));
			*p = '/';
		}
	free(s);
}

static void store(const char *name, struct lines *l, mode_t mode)
{
	size_t size = strlen(name) + 16;
	char *tmp = need(malloc(size));
	FILE *f;
	int fd;
	struct stat st;
	if (!lstat(name, &st) && !S_ISREG(st.st_mode)) {
		if (!(f = fopen(name, "w")))
			fatal("%s: %s", name, strerror(errno));
		for (long i = 0; i < l->n; i++)
			fwrite(l->v[i].p, 1, l->v[i].n, f);
		if (fflush(f) || fclose(f))
			fatal("%s: %s", name, strerror(errno));
		free(tmp);
		return;
	}
	snprintf(tmp, size, "%s.XXXXXX", name);
	fd = mkstemp(tmp);
	if (fd < 0 || !(f = fdopen(fd, "w")))
		fatal("%s: %s", tmp, strerror(errno));
	for (long i = 0; i < l->n; i++)
		fwrite(l->v[i].p, 1, l->v[i].n, f);
	if (fflush(f) || ferror(f) || fchmod(fd, mode) || fclose(f) || rename(tmp, name)) {
		int e = errno;
		unlink(tmp);
		fatal("%s: %s", name, strerror(e));
	}
	free(tmp);
}

static char *suffixed(const char *name, const char *end)
{
	size_t n = strlen(name) + strlen(end) + 1;
	char *s = need(malloc(n));
	snprintf(s, n, "%s%s", name, end);
	return s;
}

struct job {
	char *name, *target;
	struct stat st;
	mode_t mask, perm;
	long top, hunks, failed;
	int exists, skip, inexact, makes, removes;
};

static void pick_name(struct job *j, char *target)
{
	char *names[2];
	int i;
	names[0] = header_name(j->top + (reverse ? 1 : 0), &j->makes);
	names[1] = header_name(j->top + (reverse ? 0 : 1), &j->removes);
	j->name = j->target = target;
	if (target)
		return;
	for (i = 0; i < 2; i++) {
		names[i] = stripped(names[i]);
		if (names[i] && !safe(names[i])) {
			fflush(stdout);
			fprintf(stderr, "patch: ignoring unsafe file name %s\n", names[i]);
			names[i] = NULL;
		}
	}
	j->name = choose(names[0], names[1]);
}

static char *read_input(struct job *j)
{
	char *data;
	FILE *f;
	j->exists = j->name && !(j->target ? stat(j->name, &j->st) : lstat(j->name, &j->st));
	if (!j->name) {
		say("can't find file to patch at input line %ld\nSkipping patch.\n", j->top + 1);
		j->skip = 1;
	} else if (j->exists && !S_ISREG(j->st.st_mode)) {
		say("File %s is not a regular file -- refusing to patch\n", j->name);
		j->skip = 1;
	}
	if (!j->exists || j->skip)
		return NULL;
	if (!(f = fopen(j->name, "r")))
		fatal("%s: %s", j->name, strerror(errno));
	data = load(f, j->name, &input);
	fclose(f);
	return data;
}

static void check_first(struct job *j, const struct hunk *h)
{
	j->skip = 1;
	if (!j->exists && h->s[0].count) {
		say("can't find file to patch at input line %ld: %s\nSkipping patch.\n", j->top + 1, j->name);
	} else if (j->exists && input.n && j->makes && !h->s[0].count) {
		say("The next patch would create the file %s,\nwhich already exists!  Skipping patch.\n", j->name);
	} else if (j->exists && !input.n && h->s[0].count && !h->s[1].count) {
		say("The next patch would empty out the file %s,\nwhich is already empty!  Skipping patch.\n", j->name);
	} else {
		say("%s file %s\n", dry ? "checking" : "patching", j->name);
		j->skip = 0;
	}
}

static void try_hunk(struct job *j, struct hunk *h)
{
	long where = -1, fuzz, most = h->before > h->after ? h->before : h->after;
	for (fuzz = 0; !j->skip && fuzz <= most && fuzz <= max_fuzz; fuzz++) {
		if ((where = locate(h, &h->s[0], fuzz)) >= 0)
			break;
		if (j->hunks == 1 && locate(h, &h->s[1], fuzz) >= 0) {
			say("%s patch detected!  Skipping patch.\n", reverse ? "Unreversed" : "Reversed (or previously applied)");
			j->skip = 2;
		}
	}
	if (where < 0) {
		if (!j->skip)
			printf("Hunk #%ld FAILED at %ld.\n", j->hunks, h->s[0].start + in_offset + out_offset);
		j->failed++;
		reject(h);
		return;
	}
	in_offset = where + (h->s[0].count > 0) - h->s[0].start;
	if (fuzz || in_offset) {
		j->inexact = 1;
		say("Hunk #%ld succeeded at %ld", j->hunks, where + 1 + out_offset);
		if (fuzz)
			say(" with fuzz %ld", fuzz);
		if (in_offset)
			say(" (offset %ld line%s)", in_offset, in_offset == 1 ? "" : "s");
		say(".\n");
	}
	apply(h, where, fuzz);
	out_offset += h->s[1].count - h->s[0].count;
}

static void finish_result(void)
{
	long i;
	for (; frozen < input.n; frozen++)
		add(&result, input.v[frozen].p, input.v[frozen].n);
	for (i = 0; i + 1 < result.n; i++) {
		struct text *t = &result.v[i];
		char *s;
		if (t->n && t->p[t->n - 1] == '\n')
			continue;
		s = copy(t->p, t->n + 1);
		s[t->n++] = '\n';
		t->p = s;
	}
}

static void save_original(const struct job *j)
{
	char *orig = suffixed(j->name, ".orig");
	unlink(orig);
	if (link(j->name, orig))
		store(orig, &input, j->perm);
	free(orig);
}

static void remove_file(const struct job *j)
{
	char *slash;
	if (j->exists && unlink(j->name))
		fatal("%s: %s", j->name, strerror(errno));
	while (!j->target && (slash = strrchr(j->name, '/'))) {
		*slash = 0;
		if (rmdir(j->name))
			break;
	}
}

static void write_result(const struct job *j)
{
	if (!j->target && !j->exists)
		parents(j->name);
	if (j->exists && !output && (backup || j->inexact || j->failed))
		save_original(j);
	if (!output && !result.n && !j->failed && (j->removes || remove_empty))
		remove_file(j);
	else
		store(output ? output : j->name, &result, j->perm);
}

static void save_rejects(const struct job *j)
{
	char *name = suffixed(output ? output : j->name, ".rej");
	struct lines all = { 0 };
	long i;
	for (i = 0; i < 2; i++) {
		struct text l = patch.v[j->top + (reverse ? !i : i)];
		char *s = copy(l.p, l.n);
		memcpy(s, i ? "+++" : "---", 3);
		add(&all, s, l.n);
	}
	for (i = 0; i < rejects.n; i++)
		add(&all, rejects.v[i].p, rejects.v[i].n);
	unlink(name);
	store(name, &all, 0666 & ~j->mask);
	printf(" -- saving rejects to file %s", name);
	free(name);
	free(all.v);
}

static int one_file(char *target, long top, int mode)
{
	struct job j = { 0 };
	struct hunk h = { 0 };
	char *data;
	j.top = top;
	j.mask = umask(0);
	umask(j.mask);
	input.n = result.n = rejects.n = 0;
	frozen = in_offset = out_offset = 0;
	pick_name(&j, target);
	data = read_input(&j);
	for (at = top + 2; starts(at, "@@ -");) {
		read_hunk(&h);
		if (++j.hunks == 1 && !j.skip)
			check_first(&j, &h);
		try_hunk(&j, &h);
	}
	if (!j.hunks)
		bad();
	finish_result();
	j.perm = j.exists ? j.st.st_mode & 07777 : 0666 & ~j.mask;
	if (mode >= 0)
		j.perm = mode & 0111 ? j.perm | (0111 & ~j.mask) : j.perm & ~0111;
	if (!j.skip && j.failed < j.hunks && !dry)
		write_result(&j);
	if (j.failed) {
		printf("%ld out of %ld hunk%s %s", j.failed, j.hunks, j.hunks == 1 ? "" : "s", j.skip ? "ignored" : "FAILED");
		if (!dry && j.skip != 1)
			save_rejects(&j);
		putchar('\n');
	} else if (!j.skip && j.removes && result.n && !output) {
		printf("Not deleting file %s as content differs from patch\n", j.name);
		j.failed = 1;
	}
	free(data);
	return j.failed > 0;
}

static char *shorten(char *arg)
{
	static const struct { const char *name, *flag; } map[] = {
		{ "strip=", "-p" }, { "directory=", "-d" }, { "input=", "-i" }, { "fuzz=", "-F" },
		{ "output=", "-o" }, { "reverse", "-R" }, { "forward", "-N" }, { "backup", "-b" },
		{ "quiet", "-s" }, { "silent", "-s" }, { "force", "-f" }, { "batch", "-t" },
		{ "remove-empty-files", "-E" }, { "ignore-whitespace", "-l" }, { "unified", "-u" },
		{ "dry-run", "-C" },
	};
	if (strncmp(arg, "--", 2) || !arg[2])
		return arg;
	for (size_t i = 0; i < sizeof map / sizeof *map; i++) {
		size_t n = strlen(map[i].name);
		int value = map[i].name[n - 1] == '=';
		if (value ? !strncmp(arg + 2, map[i].name, n) && arg[2 + n] : !strcmp(arg + 2, map[i].name)) {
			char *s = need(malloc(strlen(arg) + 1));
			strcpy(s, map[i].flag);
			if (value)
				strcat(s, arg + 2 + n);
			return s;
		}
	}
	return arg;
}

static long number(const char *s)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (!isdigit((unsigned char)*s) || *end || n > INT_MAX)
		fatal("'%s' is not a number", s);
	return n;
}

int main(int argc, char **argv)
{
	const char *from = NULL, *dir = NULL;
	char *target = NULL;
	FILE *f = stdin;
	int c, status = 0, found = 0, mode = -1;
	const char *pending = NULL;
	for (int i = 1; i < argc && strcmp(argv[i], "--"); i++)
		argv[i] = shorten(argv[i]);
	while ((c = getopt(argc, argv, "bCd:EfF:i:lNo:p:Rstu")) != -1)
		switch (c) {
		case 'b': backup = 1; break;
		case 'C': dry = 1; break;
		case 'd': dir = optarg; break;
		case 'E': remove_empty = 1; break;
		case 'F': max_fuzz = number(optarg); break;
		case 'i': from = optarg; break;
		case 'l': loose = 1; break;
		case 'N': break;
		case 'o': output = optarg; break;
		case 'p': strip = number(optarg); break;
		case 'R': reverse = 1; break;
		case 's': quiet = 1; break;
		case 'f': case 't': case 'u': break;
		default: goto usage;
		}
	if (argc - optind > 2)
		goto usage;
	if (optind < argc)
		target = argv[optind++];
	if (optind < argc)
		from = argv[optind];
	if (dir && chdir(dir))
		fatal("%s: %s", dir, strerror(errno));
	if (from && strcmp(from, "-") && !(f = fopen(from, "r")))
		fatal("%s: %s", from, strerror(errno));
	load(f, from ? from : "-", &patch);
	for (long i = 0; i <= patch.n;) {
		int git = starts(i, "diff --git ");
		if ((git || i == patch.n) && pending) {
			printf("patch: line %ld: %s is not supported, skipped\n", i, pending);
			status = 1;
		}
		if (git) {
			pending = NULL;
			mode = -1;
			found = 1;
		} else if (starts(i, reverse ? "old mode 100" : "new mode 100") ||
			starts(i, reverse ? "deleted file mode 100" : "new file mode 100")) {
			char *s = copy(patch.v[i].p, patch.v[i].n);
			mode = strtol(strstr(s, "mode 100") + 8, NULL, 8);
			free(s);
			pending = "a mode change or empty file without content";
		} else if (starts(i, "new mode ") || starts(i, "deleted file mode ") || starts(i, "new file mode 100")) {
			pending = "a mode change or empty file without content";
		} else if (starts(i, "new file mode ")) {
			pending = "a link or special file";
		} else if (starts(i, "rename to ") || starts(i, "copy to ")) {
			pending = "a rename or copy";
		} else if (starts(i, "GIT binary patch")) {
			pending = "a binary patch";
		} else if (starts(i, "--- ") && starts(i + 1, "+++ ") && starts(i + 2, "@@ -")) {
			int whole = !pending || !strncmp(pending, "a mode", 6);
			found = 1;
			if (whole) {
				pending = NULL;
				status |= one_file(target, i, mode);
				mode = -1;
				i = at;
				continue;
			}
		}
		i++;
	}
	if (!found)
		fatal("**** Only garbage was found in the patch input.");
	return status;
usage:
	fprintf(stderr, "usage: patch [-bCEflNRstu] [-d DIR] [-F FUZZ] [-i PATCH] [-o FILE] [-p N] [FILE [PATCH]]\n");
	return 2;
}
