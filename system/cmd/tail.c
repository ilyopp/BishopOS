#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static long count = 10;
static int bytes, from_start;

static int parse(const char *s, long *out)
{
	char *end;
	long mul = 1;
	from_start = *s == '+';
	if (*s == '+' || *s == '-')
		s++;
	if (*s < '0' || *s > '9')
		return -1;
	*out = strtol(s, &end, 10);
	if (*end == 'b')
		mul = 512, end++;
	else if (*end == 'K' || *end == 'k')
		mul = 1024, end++;
	else if (*end == 'M')
		mul = 1024 * 1024, end++;
	else if (*end == 'G')
		mul = 1024L * 1024 * 1024, end++;
	if (*end)
		return -1;
	*out *= mul;
	return 0;
}

static void out(const char *p, size_t n)
{
	size_t off = 0;
	ssize_t w;
	while (off < n) {
		w = write(1, p + off, n - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			exit(1);
		off += w;
	}
}

static int tail(int fd, const char *name)
{
	char *buf = NULL, *p;
	size_t len = 0, cap = 0, start;
	ssize_t n;
	long k;
	for (;;) {
		if (len == cap) {
			cap = cap ? cap * 2 : 65536;
			p = realloc(buf, cap);
			if (!p) {
				free(buf);
				dprintf(2, "tail: %s: %s\n", name, strerror(ENOMEM));
				return 1;
			}
			buf = p;
		}
		n = read(fd, buf + len, cap - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			dprintf(2, "tail: error reading '%s': %s\n", name, strerror(errno));
			free(buf);
			return 1;
		}
		if (n == 0)
			break;
		len += n;
	}
	if (bytes) {
		if (from_start) {
			start = count > 0 ? (size_t)count - 1 : 0;
			if (start > len)
				start = len;
		}
		else
			start = (size_t)count < len ? len - count : 0;
	} else if (from_start) {
		for (start = 0, k = 1; k < count && start < len; start++)
			if (buf[start] == '\n')
				k++;
	} else {
		start = len;
		k = 0;
		if (start && buf[start - 1] == '\n')
			start--;
		while (start > 0) {
			if (buf[start - 1] == '\n' && ++k >= count)
				break;
			start--;
		}
		if (count == 0)
			start = len;
	}
	out(buf + start, len - start);
	free(buf);
	return 0;
}

int main(int argc, char **argv)
{
	struct timespec delay = { 1, 0 };
	char legacy[64], chunk[8192];
	int c, i, ret = 0, verbose = 0, quiet = 0, follow = 0, nfiles, *fds, last = -1;
	ssize_t n;
	argv[0] = "tail";
	if (argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9') {
		snprintf(legacy, sizeof legacy, "-n%s", argv[1] + 1);
		argv[1] = legacy;
	}
	while ((c = getopt(argc, argv, "n:c:qvfF")) != -1) {
		switch (c) {
		case 'n': case 'c':
			bytes = c == 'c';
			if (parse(optarg, &count) < 0) {
				dprintf(2, "tail: invalid number of %s: '%s'\n", bytes ? "bytes" : "lines", optarg);
				return 1;
			}
			break;
		case 'q': quiet = 1; verbose = 0; break;
		case 'v': verbose = 1; quiet = 0; break;
		case 'f': case 'F': follow = 1; break;
		default:
			dprintf(2, "Try 'tail --help' for more information.\n");
			return 1;
		}
	}
	nfiles = argc - optind;
	if (!nfiles) {
		if (verbose)
			out("==> 'standard input' <==\n", 25);
		return tail(0, "standard input");
	}
	fds = malloc(nfiles * sizeof *fds);
	if (!fds)
		return 1;
	for (i = 0; i < nfiles; i++) {
		const char *name = argv[optind + i];
		fds[i] = strcmp(name, "-") ? open(name, O_RDONLY) : 0;
		if (fds[i] < 0) {
			dprintf(2, "tail: cannot open '%s' for reading: %s\n", name, strerror(errno));
			ret = 1;
			continue;
		}
		if ((nfiles > 1 && !quiet) || verbose)
			dprintf(1, "%s==> %s <==\n", last >= 0 ? "\n" : "", fds[i] ? name : "'standard input'");
		ret |= tail(fds[i], name);
		last = i;
	}
	if (follow && last < 0 && nfiles) {
		dprintf(2, "tail: no files remaining\n");
		return 1;
	}
	while (follow) {
		for (i = 0; i < nfiles; i++) {
			if (fds[i] < 0)
				continue;
			while ((n = read(fds[i], chunk, sizeof chunk)) > 0) {
				if (i != last && ((nfiles > 1 && !quiet) || verbose))
					dprintf(1, "\n==> %s <==\n", argv[optind + i]);
				last = i;
				out(chunk, n);
			}
		}
		nanosleep(&delay, NULL);
	}
	return ret;
}
