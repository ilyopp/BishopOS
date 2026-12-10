#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int cat(int fd, const char *name)
{
	char buf[8192];
	ssize_t n, w, off;
	while ((n = read(fd, buf, sizeof buf)) > 0) {
		for (off = 0; off < n; off += w) {
			w = write(1, buf + off, n - off);
			if (w < 0) {
				dprintf(2, "cat: write error: %s\n", strerror(errno));
				return 1;
			}
		}
	}
	if (n < 0) {
		dprintf(2, "cat: %s: %s\n", name, strerror(errno));
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int i, fd, ret = 0;
	if (argc < 2)
		return cat(0, "-");
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-")) {
			ret |= cat(0, "-");
			continue;
		}
		fd = open(argv[i], O_RDONLY);
		if (fd < 0) {
			dprintf(2, "cat: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
			continue;
		}
		ret |= cat(fd, argv[i]);
		close(fd);
	}
	return ret;
}
