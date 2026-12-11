#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

struct counts {
	unsigned long v[4];
};

static int show[4], width = 1;

static int count(int fd, const char *name, struct counts *c)
{
	char buf[65536];
	ssize_t n, i;
	int in_word = 0;
	unsigned char ch;
	memset(c, 0, sizeof *c);
	while ((n = read(fd, buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			dprintf(2, "wc: %s: %s\n", name, strerror(errno));
			return 1;
		}
		c->v[3] += n;
		for (i = 0; i < n; i++) {
			ch = buf[i];
			if (ch == '\n')
				c->v[0]++;
			if ((ch & 0xc0) != 0x80)
				c->v[2]++;
			if (ch == ' ' || (ch >= '\t' && ch <= '\r')) {
				in_word = 0;
			} else if ((ch >= 0x20 && ch < 0x7f) || ch >= 0x80) {
				if (!in_word)
					c->v[1]++;
				in_word = 1;
			}
		}
	}
	return 0;
}

static void print(struct counts *c, const char *name)
{
	int i, first = 1;
	for (i = 0; i < 4; i++) {
		if (!show[i])
			continue;
		printf(first ? "%*lu" : " %*lu", width, c->v[i]);
		first = 0;
	}
	if (name)
		printf(" %s", name);
	putchar('\n');
}

int main(int argc, char **argv)
{
	struct counts c, total = { { 0 } };
	struct stat st;
	unsigned long regular = 0;
	int opt, i, fd, ret = 0, nfiles, nshow = 0, minimum = 1;
	argv[0] = "wc";
	while ((opt = getopt(argc, argv, "lwmc")) != -1) {
		switch (opt) {
		case 'l': show[0] = 1; break;
		case 'w': show[1] = 1; break;
		case 'm': show[2] = 1; break;
		case 'c': show[3] = 1; break;
		default:
			dprintf(2, "Try 'wc --help' for more information.\n");
			return 1;
		}
	}
	for (i = 0; i < 4; i++)
		nshow += show[i];
	if (!nshow) {
		show[0] = show[1] = show[3] = 1;
		nshow = 3;
	}
	nfiles = argc - optind;
	if (!nfiles) {
		if (nshow > 1 && fstat(0, &st) == 0 && S_ISREG(st.st_mode))
			for (regular = st.st_size; regular >= 10; regular /= 10)
				width++;
		else if (nshow > 1)
			width = 7;
		if (count(0, "standard input", &c))
			return 1;
		print(&c, NULL);
		return 0;
	}
	for (i = optind; i < argc; i++) {
		if (strcmp(argv[i], "-") ? stat(argv[i], &st) < 0 : fstat(0, &st) < 0)
			continue;
		if (S_ISREG(st.st_mode))
			regular += st.st_size;
		else
			minimum = 7;
	}
	if (nshow > 1 || nfiles > 1) {
		for (; regular >= 10; regular /= 10)
			width++;
		if (width < minimum)
			width = minimum;
	}
	for (i = optind; i < argc; i++) {
		fd = strcmp(argv[i], "-") ? open(argv[i], O_RDONLY) : 0;
		if (fd < 0) {
			dprintf(2, "wc: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
			continue;
		}
		if (count(fd, argv[i], &c)) {
			ret = 1;
		} else {
			print(&c, argv[i]);
			for (opt = 0; opt < 4; opt++)
				total.v[opt] += c.v[opt];
		}
		if (fd)
			close(fd);
	}
	if (nfiles > 1)
		print(&total, "total");
	return ret;
}
