#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define O_NONBLOCK 04000

static int raw;

static void record(char *rec, size_t len)
{
	char *semi = memchr(rec, ';', len), *end, *p;
	unsigned long pri, usec;
	if (!semi)
		return;
	pri = strtoul(rec, &p, 10);
	strtoul(p + 1, &p, 10);
	usec = strtoul(p + 1, NULL, 10);
	end = memchr(semi, '\n', rec + len - semi);
	if (!end)
		end = rec + len;
	if (raw)
		printf("<%lu>", pri);
	printf("[%5lu.%06lu] ", usec / 1000000, usec % 1000000);
	for (p = semi + 1; p < end; p++) {
		if (p[0] == '\\' && p[1] == 'x' && p + 3 < end) {
			int c = (int)strtoul((char[]){ p[2], p[3], 0 }, NULL, 16);
			putchar(c);
			p += 3;
		} else {
			putchar(*p);
		}
	}
	putchar('\n');
}

static int from_syslog(void)
{
	int size = klogctl(10, NULL, 0), n;
	char *buf, *p, *line;
	if (size <= 0)
		size = 1 << 17;
	buf = malloc(size + 1);
	if (!buf)
		return 1;
	n = klogctl(3, buf, size);
	if (n < 0) {
		dprintf(2, "dmesg: read kernel buffer failed: %s\n", strerror(errno));
		return 1;
	}
	buf[n] = 0;
	for (line = buf; *line; line = p + 1) {
		p = strchr(line, '\n');
		if (!p)
			p = line + strlen(line);
		if (!raw && line[0] == '<' && line[1] && (line[2] == '>' || (line[2] && line[3] == '>')))
			line = strchr(line, '>') + 1;
		printf("%.*s\n", (int)(p - line), line);
		if (!*p)
			break;
	}
	free(buf);
	return 0;
}

int main(int argc, char **argv)
{
	char rec[8192];
	ssize_t n;
	int c, fd, clear = 0, level = -1;
	argv[0] = "dmesg";
	while ((c = getopt(argc, argv, "cCrn:")) != -1) {
		switch (c) {
		case 'c': clear = 1; break;
		case 'C': clear = 2; break;
		case 'r': raw = 1; break;
		case 'n': level = atoi(optarg); break;
		default:
			dprintf(2, "Try 'dmesg --help' for more information.\n");
			return 1;
		}
	}
	if (level >= 0) {
		if (klogctl(8, NULL, level) < 0) {
			dprintf(2, "dmesg: klogctl failed: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	if (clear != 2) {
		fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
		if (fd < 0) {
			if (from_syslog())
				return 1;
		} else {
			for (;;) {
				n = read(fd, rec, sizeof rec - 1);
				if (n < 0 && errno == EPIPE)
					continue;
				if (n <= 0)
					break;
				record(rec, n);
			}
			close(fd);
		}
	}
	if (clear && klogctl(5, NULL, 0) < 0) {
		dprintf(2, "dmesg: klogctl failed: %s\n", strerror(errno));
		return 1;
	}
	return 0;
}
