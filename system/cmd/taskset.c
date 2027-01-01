#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WORDS 16

static int parse_list(const char *s, unsigned long *m)
{
	char *end;
	memset(m, 0, WORDS * sizeof *m);
	while (*s) {
		long a = strtol(s, &end, 10), b = a, step = 1;
		if (end == s)
			return -1;
		s = end;
		if (*s == '-') {
			b = strtol(s + 1, &end, 10);
			if (end == s + 1)
				return -1;
			s = end;
			if (*s == ':') {
				step = strtol(s + 1, &end, 10);
				s = end;
			}
		}
		if (a < 0 || b >= WORDS * 64 || a > b || step < 1)
			return -1;
		for (; a <= b; a += step)
			m[a / 64] |= 1UL << (a % 64);
		if (*s == ',')
			s++;
		else if (*s)
			return -1;
	}
	return 0;
}

static int parse_mask(const char *s, unsigned long *m)
{
	size_t n, k;
	memset(m, 0, WORDS * sizeof *m);
	if (!strncmp(s, "0x", 2) || !strncmp(s, "0X", 2))
		s += 2;
	n = strlen(s);
	if (!n || n > WORDS * 16)
		return -1;
	for (k = 0; k < n; k++) {
		char c = s[n - 1 - k];
		int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (v < 0)
			return -1;
		m[k / 16] |= (unsigned long)v << (k % 16 * 4);
	}
	return 0;
}

static void print_mask(const unsigned long *m, int list)
{
	int w, b, first = 1, started = 0;
	if (list) {
		for (b = 0; b < WORDS * 64; b++) {
			int e;
			if (!(m[b / 64] >> (b % 64) & 1))
				continue;
			for (e = b; e + 1 < WORDS * 64 && (m[(e + 1) / 64] >> ((e + 1) % 64) & 1); e++)
				;
			printf(first ? "%d" : ",%d", b);
			if (e > b)
				printf("-%d", e);
			first = 0;
			b = e;
		}
		putchar('\n');
		return;
	}
	for (w = WORDS - 1; w >= 0; w--) {
		if (!started && !m[w] && w)
			continue;
		printf(started ? "%016lx" : "%lx", m[w]);
		started = 1;
	}
	putchar('\n');
}

int main(int argc, char **argv)
{
	unsigned long m[WORDS];
	int i = 1, by_pid = 0, list = 0;
	for (; i < argc && argv[i][0] == '-' && argv[i][1] && argv[i][1] != '-'; i++) {
		const char *o;
		for (o = argv[i] + 1; *o; o++)
			if (*o == 'p')
				by_pid = 1;
			else if (*o == 'c')
				list = 1;
			else if (*o != 'a')
				goto usage;
	}
	if (by_pid && argc - i == 1) {
		long pid = strtol(argv[i], NULL, 10);
		memset(m, 0, sizeof m);
		if (syscall(204, pid, sizeof m, m) < 0) {
			fprintf(stderr, "taskset: failed to get pid %ld's affinity: %s\n", pid, strerror(errno));
			return 1;
		}
		printf("pid %ld's current affinity %s: ", pid, list ? "list" : "mask");
		print_mask(m, list);
		return 0;
	}
	if (argc - i < 2)
		goto usage;
	if ((list ? parse_list(argv[i], m) : parse_mask(argv[i], m)) < 0) {
		fprintf(stderr, "taskset: failed to parse CPU %s: %s\n", list ? "list" : "mask", argv[i]);
		return 1;
	}
	if (by_pid) {
		long pid = strtol(argv[i + 1], NULL, 10);
		unsigned long old[WORDS] = { 0 };
		syscall(204, pid, sizeof old, old);
		if (syscall(203, pid, sizeof m, m) < 0) {
			fprintf(stderr, "taskset: failed to set pid %ld's affinity: %s\n", pid, strerror(errno));
			return 1;
		}
		printf("pid %ld's current affinity %s: ", pid, list ? "list" : "mask");
		print_mask(old, list);
		syscall(204, pid, sizeof m, m);
		printf("pid %ld's new affinity %s: ", pid, list ? "list" : "mask");
		print_mask(m, list);
		return 0;
	}
	if (syscall(203, 0, sizeof m, m) < 0) {
		fprintf(stderr, "taskset: failed to set affinity: %s\n", strerror(errno));
		return 1;
	}
	execvp(argv[i + 1], argv + i + 1);
	fprintf(stderr, "taskset: %s: %s\n", argv[i + 1], strerror(errno));
	return errno == ENOENT ? 127 : 126;
usage:
	fprintf(stderr, "usage: taskset [-c] MASK|LIST COMMAND [ARG]...\n       taskset -p [-c] [MASK|LIST] PID\n");
	return 1;
}
