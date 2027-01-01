#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>

static char *text;
static size_t len, *lines, nlines;
static int tty = -1, rows = 24, cols = 80, numbers, quit_eof;
static struct termios saved;
static struct regex *re;
static char pattern[256], name[512];

static void restore(void)
{
	if (tty >= 0) {
		tcsetattr(tty, TCSANOW, &saved);
		dprintf(1, "\r\033[K");
	}
}

static void on_signal(int sig)
{
	restore();
	signal(sig, SIG_DFL);
	raise(sig);
}

static int load(int fd)
{
	size_t cap = 0;
	ssize_t n;
	for (;;) {
		if (len + 65536 > cap && !(text = realloc(text, cap = cap * 2 + 65536)))
			return -1;
		n = read(fd, text + len, 65536);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		len += n;
	}
	return 0;
}

static void split_lines(void)
{
	size_t i, cap = 1024;
	nlines = 0;
	free(lines);
	if (!(lines = malloc(cap * sizeof *lines)))
		exit(1);
	lines[nlines++] = 0;
	for (i = 0; i < len; i++)
		if (text[i] == '\n' && i + 1 < len) {
			if (nlines == cap && !(lines = realloc(lines, (cap *= 2) * sizeof *lines)))
				exit(1);
			lines[nlines++] = i + 1;
		}
	if (!len)
		nlines = 0;
}

static size_t line_end(size_t i)
{
	return i + 1 < nlines ? lines[i + 1] - 1 : len && text[len - 1] == '\n' ? len - 1 : len;
}

static int key(void)
{
	unsigned char c[4];
	struct pollfd p = { tty, POLLIN, 0 };
	if (read(tty, c, 1) != 1)
		return 'q';
	if (c[0] != 27)
		return c[0];
	if (poll(&p, 1, 50) <= 0 || read(tty, c + 1, 1) != 1 || (c[1] != '[' && c[1] != 'O'))
		return 27;
	if (read(tty, c + 2, 1) != 1)
		return 27;
	switch (c[2]) {
	case 'A': return 'k';
	case 'B': return 'j';
	case 'H': return 'g';
	case 'F': return 'G';
	case '5': read(tty, c + 3, 1); return 'b';
	case '6': read(tty, c + 3, 1); return ' ';
	}
	return 0;
}

static int matches(size_t i)
{
	char buf[4096];
	size_t s = lines[i], e = line_end(i);
	if (!re)
		return 0;
	snprintf(buf, sizeof buf, "%.*s", (int)(e - s), text + s);
	return rx_exec(re, buf);
}

static void draw(size_t top)
{
	char out[1 << 15];
	size_t i, o = 0;
	o += snprintf(out + o, sizeof out - o, "\033[H");
	for (i = top; i < top + rows - 1 && i < nlines; i++) {
		size_t s = lines[i], e = line_end(i), k;
		int col = 0, hl = matches(i);
		if (numbers)
			o += snprintf(out + o, sizeof out - o, "\033[2m%6zu\033[0m ", i + 1), col += 7;
		if (hl)
			o += snprintf(out + o, sizeof out - o, "\033[7m");
		for (k = s; k < e && o < sizeof out - 64; k++) {
			unsigned char ch = (unsigned char)text[k];
			if (ch == '\t') {
				do
					out[o++] = ' ';
				while (++col % 8 && col < cols);
			} else if (ch == '\r')
				continue;
			else if (ch < 32 || ch == 127) {
				out[o++] = '^';
				out[o++] = ch == 127 ? '?' : ch + 64;
				col += 2;
			} else {
				out[o++] = ch;
				if ((ch & 0xc0) != 0x80)
					col++;
			}
			if (col >= cols)
				break;
		}
		if (hl)
			o += snprintf(out + o, sizeof out - o, "\033[0m");
		o += snprintf(out + o, sizeof out - o, "%s\r\n", col < cols ? "\033[K" : "");
	}
	for (; i < top + rows - 1; i++)
		o += snprintf(out + o, sizeof out - o, "~\033[K\r\n");
	o += snprintf(out + o, sizeof out - o, "\033[7m %s %zu-%zu/%zu %s\033[0m\033[K", *name ? name : "(stdin)", nlines ? top + 1 : 0,
		      top + rows - 1 < nlines ? top + rows - 1 : nlines, nlines,
		      top + rows - 1 >= nlines ? "(END) q: quit" : "space: next  b: back  /: search  q: quit");
	write(1, out, o);
}

static int prompt(char *buf, size_t n)
{
	size_t k = 0;
	int c;
	dprintf(1, "\r\033[K/");
	for (;;) {
		c = key();
		if (c == '\r' || c == '\n')
			break;
		if (c == 27 || c == 3)
			return 0;
		if ((c == 127 || c == 8) && k) {
			k--;
			dprintf(1, "\b \b");
		} else if (c >= 32 && c < 256 && k + 1 < n) {
			buf[k++] = (char)c;
			write(1, &buf[k - 1], 1);
		}
	}
	buf[k] = 0;
	return 1;
}

static long search(size_t from, int dir)
{
	long i;
	if (!re || !nlines)
		return -1;
	for (i = (long)from; i >= 0 && i < (long)nlines; i += dir)
		if (matches((size_t)i))
			return i;
	return -1;
}

int main(int argc, char **argv)
{
	struct termios t;
	struct winsize ws;
	size_t top = 0, page;
	int c, fd = 0, i;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (const char *o = argv[i] + 1; *o; o++)
			if (*o == 'N')
				numbers = 1;
			else if (*o == 'S')
				;
			else if (*o == 'E' || *o == 'F')
				quit_eof = 1;
			else if (*o != 'R' && *o != 'X')
				goto usage;
	if (i < argc) {
		snprintf(name, sizeof name, "%s", argv[i]);
		if ((fd = open(argv[i], O_RDONLY | O_CLOEXEC)) < 0) {
			fprintf(stderr, "less: %s: %s\n", argv[i], strerror(errno));
			return 1;
		}
	} else if (isatty(0))
		goto usage;
	if (load(fd) < 0) {
		perror("less");
		return 1;
	}
	if (!isatty(1)) {
		fwrite(text, 1, len, stdout);
		return 0;
	}
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 2 && ws.ws_col > 10) {
		rows = ws.ws_row;
		cols = ws.ws_col;
	}
	split_lines();
	if (quit_eof && nlines < (size_t)rows) {
		fwrite(text, 1, len, stdout);
		return 0;
	}
	if ((tty = open("/dev/tty", O_RDONLY | O_CLOEXEC)) < 0) {
		fwrite(text, 1, len, stdout);
		return 0;
	}
	tcgetattr(tty, &saved);
	t = saved;
	t.c_lflag &= ~(ICANON | ECHO);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	tcsetattr(tty, TCSANOW, &t);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	page = (size_t)rows - 1;
	for (;;) {
		size_t last = nlines > page ? nlines - page : 0;
		if (top > last)
			top = last;
		draw(top);
		c = key();
		if (c == 'q' || c == 'Q')
			break;
		switch (c) {
		case ' ': case 'f': case 'z': top += page; break;
		case 'b': case 'w': top = top > page ? top - page : 0; break;
		case 'j': case '\r': case '\n': case 'e': top++; break;
		case 'k': case 'y': if (top) top--; break;
		case 'd': top += page / 2; break;
		case 'u': top = top > page / 2 ? top - page / 2 : 0; break;
		case 'g': case '<': top = 0; break;
		case 'G': case '>': top = last; break;
		case '/':
			if (prompt(pattern, sizeof pattern) && *pattern) {
				rx_free(re);
				re = rx_compile(pattern, RX_EXTENDED);
			}
			{
				long r = search(top, 1);
				if (r >= 0)
					top = (size_t)r;
			}
			break;
		case 'n': {
			long r = search(top + 1, 1);
			if (r >= 0)
				top = (size_t)r;
			break;
		}
		case 'N': {
			long r = top ? search(top - 1, -1) : -1;
			if (r >= 0)
				top = (size_t)r;
			break;
		}
		}
	}
	restore();
	return 0;
usage:
	fprintf(stderr, "usage: less [-N] [-S] [-F] FILE  |  COMMAND | less\n");
	return 1;
}
