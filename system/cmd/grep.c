#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static struct regex **res;
static int npat, rxflags, mflags;
static int invert, count_only, list, list_missing, quiet, silent, number, only, recursive;
static long last_printed;
static int last_file_printed, with_name = -1, after, before, errors, any, delim = '\n', text, implicit;
static long max_count = -1;

struct line {
	long long off;
	char *s;
	size_t size;
	ssize_t len;
	long no;
};

static void add_pattern(const char *p, size_t len, int fixed)
{
	char *buf = malloc(len * 2 + 1), *d = buf;
	size_t i;
	struct regex **r;
	if (!buf)
		exit(2);
	for (i = 0; i < len; i++) {
		if (fixed && strchr(".[]*^$\\", p[i]))
			*d++ = '\\';
		*d++ = p[i];
	}
	*d = 0;
	r = realloc(res, (npat + 1) * sizeof *r);
	if (!r)
		exit(2);
	res = r;
	res[npat] = rx_compile(buf, fixed ? rxflags & ~RX_EXTENDED : rxflags);
	if (!res[npat]) {
		dprintf(2, "grep: Invalid regular expression\n");
		exit(2);
	}
	npat++;
	free(buf);
}

static void add_patterns(const char *s, int fixed)
{
	const char *e;
	for (;;) {
		e = strchr(s, '\n');
		add_pattern(s, e ? (size_t)(e - s) : strlen(s), fixed);
		if (!e)
			break;
		s = e + 1;
	}
}

static int search(const char *line, const char *from, int flags, const char **ms, const char **me)
{
	const char *bs = NULL, *be = NULL, *s, *e;
	int i;
	for (i = 0; i < npat; i++) {
		if (!rx_search(res[i], line, from, flags, &s, &e))
			continue;
		if (!bs || s < bs || (s == bs && e > be)) {
			bs = s;
			be = e;
		}
		if (!ms)
			break;
	}
	if (ms && bs) {
		*ms = bs;
		*me = be;
	}
	return bs != NULL;
}

static int matched(const struct line *l)
{
	const char *s = l->s, *end = l->s + l->len;
	for (; s <= end; s += strlen(s) + 1)
		if (search(s, s, mflags, NULL, NULL))
			return 1;
	return 0;
}

static int offsets;

static void prefix(const char *name, long no, long long off, char sep)
{
	if (with_name)
		printf("%s%c", name, sep);
	if (number)
		printf("%ld%c", no, sep);
	if (offsets)
		printf("%lld%c", off, sep);
}

static void print_line(const char *name, struct line *l, char sep)
{
	const char *s, *e, *from;
	if (only) {
		if (sep != ':' || invert)
			return;
		for (from = l->s; *from && search(l->s, from, mflags | RX_LONGEST, &s, &e);) {
			if (e == s) {
				if (!*s)
					break;
				from = s + 1;
				continue;
			}
			prefix(name, l->no, l->off + (s - l->s), ':');
			printf("%.*s", (int)(e - s), s);
			putchar(delim);
			from = e;
		}
		return;
	}
	prefix(name, l->no, l->off, sep);
	fwrite(l->s, 1, l->len, stdout);
	putchar(delim);
}

static int grep(FILE *f, const char *name)
{
	struct line cur = { 0 }, *ring = NULL;
	long matches = 0, pending_after = 0, nring = 0, i;
	int binary = 0, sel;
	long long next = 0;
	ssize_t n;
	if (before) {
		ring = calloc(before, sizeof *ring);
		if (!ring)
			exit(2);
	}
	while ((n = getdelim(&cur.s, &cur.size, delim, f)) > 0) {
		cur.no++;
		cur.off = next;
		next += n;
		if (cur.s[n - 1] == delim)
			cur.s[--n] = 0;
		cur.len = n;
		if (!text && delim == '\n' && memchr(cur.s, 0, n))
			binary = 1;
		if (max_count >= 0 && matches >= max_count) {
			if (!pending_after)
				break;
		}
		sel = matched(&cur) != invert;
		if (sel && !(max_count >= 0 && matches >= max_count)) {
			matches++;
			any = 1;
			if (quiet)
				break;
			if (list || list_missing)
				break;
			if (count_only)
				continue;
			if (binary)
				break;
			if ((before || after) && last_file_printed && (!last_printed || cur.no - nring > last_printed + 1))
				printf("--\n");
			last_file_printed = 1;
			for (i = nring; i > 0; i--) {
				struct line *r = &ring[(cur.no - i) % before];
				print_line(name, r, '-');
			}
			nring = 0;
			print_line(name, &cur, ':');
			last_printed = cur.no;
			pending_after = after;
			continue;
		}
		if (count_only || list || list_missing || quiet)
			continue;
		if (pending_after) {
			print_line(name, &cur, '-');
			last_printed = cur.no;
			pending_after--;
			continue;
		}
		if (before) {
			struct line *r = &ring[cur.no % before];
			char *t = r->s;
			size_t ts = r->size;
			*r = cur;
			cur.s = t;
			cur.size = ts;
			if (nring < before)
				nring++;
		}
	}
	if (count_only) {
		if (with_name)
			printf("%s:", name);
		printf("%ld\n", matches);
	}
	if (list && matches)
		printf("%s\n", name);
	if (list_missing && !matches)
		printf("%s\n", name);
	if (binary && matches && !count_only && !list && !list_missing && !quiet) {
		fflush(stdout);
		printf("grep: %s: binary file matches\n", name);
	}
	free(cur.s);
	for (i = 0; i < before; i++)
		free(ring[i].s);
	free(ring);
	return matches > 0;
}

static void grep_path(const char *path, int top)
{
	struct stat st;
	struct dirent *e;
	char sub[4096];
	FILE *f;
	DIR *d;
	if ((top ? stat(path, &st) : lstat(path, &st)) < 0) {
		if (!silent)
			dprintf(2, "grep: %s: %s\n", path, strerror(errno));
		errors = 1;
		return;
	}
	if (S_ISLNK(st.st_mode) || (!top && !S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)))
		return;
	if (S_ISDIR(st.st_mode)) {
		if (!recursive) {
			if (!silent)
				dprintf(2, "grep: %s: Is a directory\n", path);
			errors = 1;
			return;
		}
		d = opendir(path);
		if (!d) {
			if (!silent)
				dprintf(2, "grep: %s: %s\n", path, strerror(errno));
			errors = 1;
			return;
		}
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			if (top && implicit)
				snprintf(sub, sizeof sub, "%s", e->d_name);
			else if (snprintf(sub, sizeof sub, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e->d_name) >= (int)sizeof sub)
				continue;
			grep_path(sub, 0);
			if (quiet && any)
				break;
		}
		closedir(d);
		return;
	}
	f = fopen(path, "r");
	if (!f) {
		if (!silent)
			dprintf(2, "grep: %s: %s\n", path, strerror(errno));
		errors = 1;
		return;
	}
	grep(f, path);
	fclose(f);
	last_printed = 0;
}

static long num(const char *s, const char *what)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (*s < '0' || *s > '9' || *end) {
		dprintf(2, "grep: %s: %s\n", s, what);
		exit(2);
	}
	return n;
}

int main(int argc, char **argv)
{
	char *pats = NULL, *line = NULL;
	size_t plen = 0, lsize = 0;
	ssize_t n;
	FILE *pf;
	int c, i, fixed = 0, have = 0, nfiles;
	{
		char *name = strrchr(argv[0], '/');
		name = name ? name + 1 : argv[0];
		if (!strcmp(name, "egrep"))
			rxflags |= RX_EXTENDED;
		else if (!strcmp(name, "fgrep"))
			fixed = 1;
	}
	argv[0] = "grep";
	for (i = 1; i < argc && strcmp(argv[i], "--"); i++) {
		if (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9') {
			after = before = num(argv[i] + 1, "invalid context length argument");
			memmove(argv + i, argv + i + 1, (argc - i) * sizeof *argv);
			argc--;
			i--;
		}
	}
	while ((c = getopt(argc, argv, "EFGiyvwxclLqsnhHorRzabUe:f:m:A:B:C:")) != -1) {
		switch (c) {
		case 'E': rxflags |= RX_EXTENDED; fixed = 0; break;
		case 'F': fixed = 1; break;
		case 'G': rxflags &= ~RX_EXTENDED; fixed = 0; break;
		case 'i': case 'y': rxflags |= RX_ICASE; break;
		case 'v': invert = 1; break;
		case 'w': mflags |= RX_WORD; break;
		case 'x': mflags |= RX_LINE; break;
		case 'c': count_only = 1; break;
		case 'l': list = 1; list_missing = 0; break;
		case 'L': list_missing = 1; list = 0; break;
		case 'q': quiet = 1; break;
		case 's': silent = 1; break;
		case 'n': number = 1; break;
		case 'b': offsets = 1; break;
		case 'U': break;
		case 'h': with_name = 0; break;
		case 'H': with_name = 1; break;
		case 'o': only = 1; break;
		case 'r': case 'R': recursive = 1; break;
		case 'z': delim = 0; break;
		case 'a': text = 1; break;
		case 'm': max_count = num(optarg, "invalid max count"); break;
		case 'A': after = num(optarg, "invalid context length argument"); break;
		case 'B': before = num(optarg, "invalid context length argument"); break;
		case 'C': after = before = num(optarg, "invalid context length argument"); break;
		case 'e': case 'f':
			if (c == 'f') {
				pf = strcmp(optarg, "-") ? fopen(optarg, "r") : stdin;
				if (!pf) {
					dprintf(2, "grep: %s: %s\n", optarg, strerror(errno));
					return 2;
				}
				while ((n = getline(&line, &lsize, pf)) > 0) {
					pats = realloc(pats, plen + n + 2);
					if (!pats)
						return 2;
					memcpy(pats + plen, line, n);
					plen += n;
					if (pats[plen - 1] != '\n')
						pats[plen++] = '\n';
				}
				if (pf != stdin)
					fclose(pf);
				have = 1;
				break;
			}
			n = strlen(optarg);
			pats = realloc(pats, plen + n + 2);
			if (!pats)
				return 2;
			memcpy(pats + plen, optarg, n);
			plen += n;
			pats[plen++] = '\n';
			have = 1;
			break;
		default:
			dprintf(2, "Usage: grep [OPTION]... PATTERNS [FILE]...\nTry 'grep --help' for more information.\n");
			return 2;
		}
	}
	if (count_only || list || list_missing || quiet)
		before = after = 0;
	if (!have) {
		if (optind >= argc) {
			dprintf(2, "Usage: grep [OPTION]... PATTERNS [FILE]...\nTry 'grep --help' for more information.\n");
			return 2;
		}
		n = strlen(argv[optind]);
		pats = malloc(n + 2);
		if (!pats)
			return 2;
		memcpy(pats, argv[optind++], n);
		plen = n;
		pats[plen++] = '\n';
	}
	if (plen) {
		pats[plen - 1] = 0;
		add_patterns(pats, fixed);
	}
	nfiles = argc - optind;
	if (with_name < 0)
		with_name = nfiles > 1 || recursive;
	if (!nfiles) {
		if (recursive) {
			implicit = 1;
			grep_path(".", 1);
		}
		else
			grep(stdin, "(standard input)");
	}
	for (i = optind; i < argc && !(quiet && any); i++) {
		if (!strcmp(argv[i], "-")) {
			grep(stdin, "(standard input)");
			last_printed = 0;
		}
		else
			grep_path(argv[i], 1);
	}
	if (quiet && any)
		return 0;
	return errors ? 2 : any ? 0 : 1;
}
