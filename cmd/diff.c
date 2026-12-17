#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

struct file {
	const char *name;
	char *data;
	size_t size;
	char **line;
	size_t *len;
	unsigned *hash;
	long n;
	int no_eol;
	struct stat st;
};

static int brief, context = -1;
static int beside, width = 130, hide, left, spaces;

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) {
		dprintf(2, "diff: memory exhausted\n");
		exit(2);
	}
	return p;
}

static int load(struct file *f)
{
	int fd = strcmp(f->name, "-") ? open(f->name, O_RDONLY | O_CLOEXEC) : 0;
	size_t cap = 65536, i;
	long k;
	if (fd < 0 || fstat(fd, &f->st) < 0) {
		dprintf(2, "diff: %s: %s\n", f->name, strerror(errno));
		return -1;
	}
	if (S_ISDIR(f->st.st_mode)) {
		dprintf(2, "diff: %s: Is a directory\n", f->name);
		close(fd);
		return -1;
	}
	f->data = xmalloc(cap);
	f->size = 0;
	for (;;) {
		ssize_t r;
		if (f->size == cap) {
			char *p = realloc(f->data, cap *= 2);
			if (!p) {
				dprintf(2, "diff: memory exhausted\n");
				exit(2);
			}
			f->data = p;
		}
		r = read(fd, f->data + f->size, cap - f->size);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			dprintf(2, "diff: %s: %s\n", f->name, strerror(errno));
			return -1;
		}
		if (!r)
			break;
		f->size += r;
	}
	if (fd)
		close(fd);
	f->n = 0;
	for (i = 0; i < f->size; i++)
		if (f->data[i] == '\n')
			f->n++;
	f->no_eol = f->size && f->data[f->size - 1] != '\n';
	if (f->no_eol)
		f->n++;
	f->line = xmalloc((f->n + 1) * sizeof *f->line);
	f->len = xmalloc((f->n + 1) * sizeof *f->len);
	f->hash = xmalloc((f->n + 1) * sizeof *f->hash);
	for (i = 0, k = 0; k < f->n; k++) {
		size_t s = i;
		unsigned h = 2166136261u;
		while (i < f->size && f->data[i] != '\n')
			h = (h ^ (unsigned char)f->data[i++]) * 16777619u;
		f->line[k] = f->data + s;
		f->len[k] = i - s;
		f->hash[k] = h;
		i++;
	}
	return 0;
}

static int binary(struct file *f)
{
	size_t n = f->size < 8192 ? f->size : 8192;
	return memchr(f->data, 0, n) != NULL;
}

static struct file A, B;

static int same(long i, long j)
{
	return A.hash[i] == B.hash[j] && A.len[i] == B.len[j] && !memcmp(A.line[i], B.line[j], A.len[i]) &&
	       (i == A.n - 1 && A.no_eol) == (j == B.n - 1 && B.no_eol);
}

static char *ops;
static long nops;

static void push(char c)
{
	ops[nops++] = c;
}

static void lcs(long a0, long a1, long b0, long b1, long *v, long *vb)
{
	long n, m, max, d, k, x, y, delta, mid_x = 0, mid_y = 0, mid_u = 0, mid_w = 0;
	int odd, found = 0;
	while (a0 < a1 && b0 < b1 && same(a0, b0)) {
		push('=');
		a0++;
		b0++;
	}
	{
		long e = 0;
		while (a1 > a0 && b1 > b0 && same(a1 - 1, b1 - 1)) {
			a1--;
			b1--;
			e++;
		}
		if (a0 == a1) {
			while (b0 < b1) {
				push('+');
				b0++;
			}
			while (e--)
				push('=');
			return;
		}
		if (b0 == b1) {
			while (a0 < a1) {
				push('-');
				a0++;
			}
			while (e--)
				push('=');
			return;
		}
		n = a1 - a0;
		m = b1 - b0;
		max = n + m;
		delta = n - m;
		odd = delta & 1;
		v[max + 1] = 0;
		vb[max + 1] = 0;
		for (d = 0; d <= (max + 1) / 2 && d <= 4096 && !found; d++) {
			for (k = -d; k <= d; k += 2) {
				if (k == -d || (k != d && v[max + k - 1] < v[max + k + 1]))
					x = v[max + k + 1];
				else
					x = v[max + k - 1] + 1;
				y = x - k;
				{
					long sx = x, sy = y;
					while (x < n && y < m && same(a0 + x, b0 + y))
						x++, y++;
					v[max + k] = x;
					if (odd && k - delta >= -(d - 1) && k - delta <= d - 1 && n - vb[max + delta - k] <= x) {
						mid_x = sx;
						mid_y = sy;
						mid_u = x;
						mid_w = y;
						found = 1;
						break;
					}
				}
			}
			if (found)
				break;
			for (k = -d; k <= d; k += 2) {
				if (k == -d || (k != d && vb[max + k - 1] < vb[max + k + 1]))
					x = vb[max + k + 1];
				else
					x = vb[max + k - 1] + 1;
				y = x - k;
				{
					long sx = x, sy = y;
					while (x < n && y < m && same(a1 - 1 - x, b1 - 1 - y))
						x++, y++;
					vb[max + k] = x;
					if (!odd && delta - k >= -d && delta - k <= d && n - v[max + delta - k] <= x) {
						mid_x = n - x;
						mid_y = m - y;
						mid_u = n - sx;
						mid_w = m - sy;
						found = 1;
						break;
					}
				}
			}
		}
		if (!found || d == 0 || (mid_x == 0 && mid_y == 0 && mid_u == n && mid_w == m)) {
			while (a0 < a1 && b0 < b1 && same(a0, b0)) {
				push('=');
				a0++;
				b0++;
			}
			while (a0 < a1) {
				push('-');
				a0++;
			}
			while (b0 < b1) {
				push('+');
				b0++;
			}
		} else {
			lcs(a0, a0 + mid_x, b0, b0 + mid_y, v, vb);
			for (x = mid_x; x < mid_u; x++)
				push('=');
			lcs(a0 + mid_u, a1, b0 + mid_w, b1, v, vb);
		}
		while (e--)
			push('=');
	}
}

static void print_line(const char *mark, struct file *f, long i)
{
	fputs(mark, stdout);
	fwrite(f->line[i], 1, f->len[i], stdout);
	putchar('\n');
	if (i == f->n - 1 && f->no_eol)
		puts("\\ No newline at end of file");
}

static void range(long a, long n, int unified)
{
	if (unified) {
		if (n == 1)
			printf("%ld", a + 1);
		else
			printf("%ld,%ld", n ? a + 1 : a, n);
	} else {
		if (n <= 1)
			printf("%ld", n ? a + 1 : a);
		else
			printf("%ld,%ld", a + 1, a + n);
	}
}

static void stamp(struct file *f)
{
	char buf[64];
	struct tm *tm;
	struct timespec now;
	time_t t = f->st.st_mtime;
	unsigned long ns = f->st.st_mtime_nsec;
	if (!S_ISREG(f->st.st_mode)) {
		clock_gettime(CLOCK_REALTIME, &now);
		t = now.tv_sec;
		ns = now.tv_nsec;
	}
	tm = localtime(&t);
	if (!tm || !strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S.", tm))
		strcpy(buf, "1970-01-01 00:00:00.");
	{
		char z[8];
		strftime(z, sizeof z, "%z", tm);
		printf("%s\t%s%09lu %s\n", f->name, buf, ns, z);
	}
}

static void normal(void)
{
	long i = 0, a = 0, b = 0;
	while (i < nops) {
		long da = 0, db = 0, k;
		if (ops[i] == '=') {
			i++, a++, b++;
			continue;
		}
		for (k = i; k < nops && ops[k] != '='; k++)
			ops[k] == '-' ? da++ : db++;
		range(a, da, 0);
		putchar(da && db ? 'c' : da ? 'd' : 'a');
		range(b, db, 0);
		putchar('\n');
		for (k = 0; k < da; k++)
			print_line("< ", &A, a + k);
		if (da && db)
			puts("---");
		for (k = 0; k < db; k++)
			print_line("> ", &B, b + k);
		a += da;
		b += db;
		i += da + db;
	}
}

static void unified(void)
{
	long i = 0, a = 0, b = 0;
	printf("--- ");
	stamp(&A);
	printf("+++ ");
	stamp(&B);
	while (i < nops) {
		long start, end, k, ha, hb, na = 0, nb = 0, sa, sb, ctx;
		if (ops[i] == '=') {
			i++, a++, b++;
			continue;
		}
		ctx = 0;
		start = i;
		while (start > 0 && ops[start - 1] == '=' && ctx < context)
			start--, ctx++;
		sa = a - ctx;
		sb = b - ctx;
		end = i;
		for (;;) {
			long run = 0;
			while (end < nops && ops[end] != '=')
				end++;
			while (end + run < nops && ops[end + run] == '=')
				run++;
			if (end + run < nops && run <= 2 * context) {
				end += run;
				continue;
			}
			end += run < context ? run : context;
			break;
		}
		for (k = start; k < end; k++) {
			if (ops[k] != '+')
				na++;
			if (ops[k] != '-')
				nb++;
		}
		printf("@@ -");
		range(sa, na, 1);
		printf(" +");
		range(sb, nb, 1);
		printf(" @@\n");
		ha = sa;
		hb = sb;
		for (k = start; k < end; k++) {
			if (ops[k] == '=') {
				print_line(" ", &A, ha);
				ha++, hb++;
			} else if (ops[k] == '-') {
				print_line("-", &A, ha++);
			} else {
				print_line("+", &B, hb++);
			}
		}
		for (k = i; k < end; k++) {
			if (ops[k] != '+')
				a++;
			if (ops[k] != '-')
				b++;
		}
		i = end;
	}
}

static int advance(int from, int to)
{
	int tab;
	if (!spaces)
		while ((tab = from + 8 - from % 8) <= to) {
			putchar('\t');
			from = tab;
		}
	for (; from < to; from++)
		putchar(' ');
	return to;
}

static int half_line(struct file *f, long i, int room)
{
	int in = 0, out = 0;
	for (size_t k = 0; k < f->len[i]; k++) {
		unsigned char c = f->line[i][k];
		if (c == '\t') {
			int next = in + 8 - in % 8;
			if (in == out) {
				int stop = next < room ? next : room;
				if (spaces)
					out = advance(out, stop);
				else if (next < room) {
					out = next;
					putchar('\t');
				}
			}
			in = next;
			continue;
		}
		if ((c & 0xc0) == 0x80) {
			if (in == out)
				putchar(c);
			continue;
		}
		if (in++ < room) {
			out = in;
			putchar(c);
		}
	}
	return out;
}

static void pair(long a, char mark, long b)
{
	int step = spaces ? 1 : 8;
	int off = (width + step + 3) / (2 * step) * step;
	int half = off - 3 < width - off ? off - 3 : width - off, col = 0;
	if (half <= 0) {
		half = 0;
		off = width;
	}
	if (mark == ' ' && hide)
		return;
	if (a >= 0)
		col = half_line(&A, a, half);
	if (mark == ' ' && left) {
		mark = '(';
		b = -1;
	}
	if (mark != ' ') {
		col = advance(col, (half + off - 1) / 2) + 1;
		putchar(mark);
	}
	if (b >= 0 && B.len[b]) {
		advance(col, off);
		half_line(&B, b, half);
	}
	putchar('\n');
}

static void side_by_side(void)
{
	long i = 0, a = 0, b = 0;
	while (i < nops) {
		long da = 0, db = 0;
		if (ops[i] == '=') {
			pair(a++, ' ', b++);
			i++;
			continue;
		}
		for (; i < nops && ops[i] != '='; i++)
			ops[i] == '-' ? da++ : db++;
		for (; da && db; da--, db--)
			pair(a++, '|', b++);
		for (; da; da--)
			pair(a++, '<', -1);
		for (; db; db--)
			pair(-1, '>', b++);
	}
}

int main(int argc, char **argv)
{
	int i, equal;
	long *v, *vb, max;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		char *a = argv[i];
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (!strcmp(a, "-u") || !strcmp(a, "--unified"))
			context = 3;
		else if (!strncmp(a, "-U", 2) || !strncmp(a, "--unified=", 10)) {
			const char *n = a[1] == 'U' ? a + 2 : a + 10;
			if (!*n && i + 1 < argc)
				n = argv[++i];
			if (*n < '0' || *n > '9') {
				dprintf(2, "diff: invalid context length '%s'\n", n);
				return 2;
			}
			context = atoi(n);
			if (context < 0)
				context = 0;
		} else if (!strcmp(a, "-q") || !strcmp(a, "--brief"))
			brief = 1;
		else if (!strcmp(a, "-y") || !strcmp(a, "--side-by-side"))
			beside = 1;
		else if (!strcmp(a, "-t") || !strcmp(a, "--expand-tabs"))
			spaces = 1;
		else if (!strcmp(a, "--suppress-common-lines"))
			hide = 1;
		else if (!strcmp(a, "--left-column"))
			left = 1;
		else if (!strncmp(a, "-W", 2) || !strncmp(a, "--width=", 8)) {
			const char *n = a[1] == 'W' ? a + 2 : a + 8;
			char *end;
			long w;
			if (!*n && i + 1 < argc)
				n = argv[++i];
			w = strtol(n, &end, 10);
			if (end == n || *end || w < 1 || w > 100000) {
				dprintf(2, "diff: invalid width '%s'\n", n);
				return 2;
			}
			width = w;
		} else {
			dprintf(2, "diff: invalid option -- '%s'\n", a + 1);
			dprintf(2, "diff: Try 'diff --help' for more information.\n");
			return 2;
		}
	}
	if (argc - i != 2) {
		if (argc - i < 2)
			dprintf(2, "diff: missing operand after '%s'\n", argv[argc - 1]);
		else
			dprintf(2, "diff: extra operand '%s'\n", argv[i + 2]);
		dprintf(2, "diff: Try 'diff --help' for more information.\n");
		return 2;
	}
	A.name = argv[i];
	B.name = argv[i + 1];
	if (load(&A) < 0 || load(&B) < 0)
		return 2;
	equal = A.size == B.size && !memcmp(A.data, B.data, A.size);
	if (equal && (!beside || brief || hide))
		return 0;
	if (brief || binary(&A) || binary(&B)) {
		printf(brief ? "Files %s and %s differ\n" : "Binary files %s and %s differ\n", A.name, B.name);
		return 1;
	}
	max = A.n + B.n;
	v = xmalloc((2 * max + 3) * sizeof *v);
	vb = xmalloc((2 * max + 3) * sizeof *vb);
	ops = xmalloc(max + 1);
	lcs(0, A.n, 0, B.n, v, vb);
	if (beside)
		side_by_side();
	else if (context >= 0)
		unified();
	else
		normal();
	if (fflush(stdout) || ferror(stdout)) {
		dprintf(2, "diff: write error\n");
		return 2;
	}
	return !equal;
}
