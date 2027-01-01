#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static const struct { const char *name; int type; } types[] = {
	{ "A", 1 }, { "NS", 2 }, { "CNAME", 5 }, { "SOA", 6 }, { "PTR", 12 }, { "MX", 15 }, { "TXT", 16 },
	{ "AAAA", 28 }, { "SRV", 33 },
};

static struct in_addr server[3];
static int servers;
static unsigned char answer[65535];

static int encode(const char *s, unsigned char *q)
{
	int len = 0;
	for (;;) {
		size_t n = strcspn(s, ".");
		if (!n && !*s)
			break;
		if (!n || n > 63 || len + n > 253)
			return -1;
		q[len++] = n;
		memcpy(q + len, s, n);
		len += n;
		s += n;
		if (*s)
			s++;
	}
	q[len++] = 0;
	return len;
}

static void safe(int c)
{
	if (c == '"' || c == '\\')
		printf("\\%c", c);
	else if (c > ' ' && c < 127)
		putchar(c);
	else
		printf("\\%03d", c);
}

static int name_at(int at, int len, char *out)
{
	int end = -1, used = 0, jumps = 0;
	for (;;) {
		int n;
		if (at >= len)
			return -1;
		n = answer[at++];
		if ((n & 0xc0) == 0xc0) {
			if (at >= len || ++jumps > 64)
				return -1;
			if (end < 0)
				end = at + 1;
			at = (n & 63) << 8 | answer[at];
			continue;
		}
		if (n > 63 || at + n > len || used + n + 2 > 256)
			return -1;
		if (!n)
			break;
		if (used)
			out[used++] = '.';
		for (int i = 0; i < n; i++) {
			int c = answer[at + i];
			out[used++] = c > ' ' && c < 127 ? c : '?';
		}
		at += n;
	}
	if (!used)
		out[used++] = '.';
	out[used] = 0;
	return end < 0 ? at : end;
}

static long now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int take(int fd, unsigned char *p, int n, long end)
{
	while (n > 0) {
		struct pollfd w = { fd, POLLIN, 0 };
		long left = end - now();
		ssize_t got;
		if (left <= 0 || poll(&w, 1, left) <= 0 || (got = recv(fd, p, n, 0)) <= 0)
			return -1;
		p += got;
		n -= got;
	}
	return 0;
}

static int by_tcp(struct sockaddr_in *to, const unsigned char *q, int qlen)
{
	unsigned char head[2] = { qlen >> 8, qlen };
	struct timeval limit = { 3, 0 };
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), len = -1;
	long end = now() + 5000;
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
	if (!connect(fd, (struct sockaddr *)to, sizeof *to) && send(fd, head, 2, MSG_NOSIGNAL) == 2 &&
	    send(fd, q, qlen, MSG_NOSIGNAL) == qlen && !take(fd, head, 2, end)) {
		len = head[0] << 8 | head[1];
		if (take(fd, answer, len, end))
			len = -1;
	}
	close(fd);
	return len;
}

static int genuine(const unsigned char *q, int qlen, int len)
{
	if (len < qlen || memcmp(answer, q, 2) || !(answer[2] & 0x80) || answer[4] || answer[5] != 1)
		return 0;
	for (int i = 12; i < qlen; i++)
		if (tolower(answer[i]) != tolower(q[i]))
			return 0;
	return 1;
}

static int ask(const char *name, int type, int *body)
{
	unsigned char q[300] = { 0 };
	int n = encode(name, q + 12), qlen;
	if (n < 0) {
		fprintf(stderr, "host: '%s' is not a valid name\n", name);
		exit(1);
	}
	if (getrandom(q, 2, 0) != 2)
		return -1;
	q[2] = 1;
	q[5] = 1;
	q[12 + n + 1] = type;
	q[12 + n + 3] = 1;
	*body = qlen = 16 + n;
	for (int turn = 0; turn < 2 * servers; turn++) {
		struct sockaddr_in to = { 0 };
		int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), len;
		long end = now() + 2500, left;
		if (fd < 0)
			return -1;
		to.sin_family = AF_INET;
		to.sin_port = htons(53);
		to.sin_addr = server[turn % servers];
		if (connect(fd, (struct sockaddr *)&to, sizeof to) || send(fd, q, qlen, 0) != qlen) {
			close(fd);
			continue;
		}
		while ((left = end - now()) > 0) {
			struct pollfd w = { fd, POLLIN, 0 };
			if (poll(&w, 1, left) <= 0 || (len = recv(fd, answer, sizeof answer, 0)) < 0)
				break;
			if (!genuine(q, qlen, len))
				continue;
			close(fd);
			if (answer[2] & 2) {
				len = by_tcp(&to, q, qlen);
				if (len < 0 || !genuine(q, qlen, len))
					return -1;
			}
			return len;
		}
		close(fd);
	}
	return -1;
}

static int number(int at)
{
	return answer[at] << 8 | answer[at + 1];
}

static void record(const char *owner, int type, int at, int size, int len)
{
	char a[256], b[256], ip[INET6_ADDRSTRLEN];
	int end = at + size, next;
	if (type == 1 && size == 4) {
		printf("%s has address %s\n", owner, inet_ntop(AF_INET, answer + at, ip, sizeof ip));
	} else if (type == 28 && size == 16) {
		printf("%s has IPv6 address %s\n", owner, inet_ntop(AF_INET6, answer + at, ip, sizeof ip));
	} else if ((type == 2 || type == 5 || type == 12) && name_at(at, len, a) >= 0) {
		printf("%s %s %s\n", owner, type == 2 ? "name server" : type == 5 ? "is an alias for" : "domain name pointer", a);
	} else if (type == 15 && size > 2 && name_at(at + 2, len, a) >= 0) {
		printf("%s mail is handled by %d %s\n", owner, number(at), a);
	} else if (type == 33 && size > 6 && name_at(at + 6, len, a) >= 0) {
		printf("%s has SRV record %d %d %d %s\n", owner, number(at), number(at + 2), number(at + 4), a);
	} else if (type == 6 && (next = name_at(at, len, a)) >= 0 && (next = name_at(next, len, b)) >= 0 && next + 20 <= end) {
		printf("%s has SOA record %s %s", owner, a, b);
		for (int i = 0; i < 5; i++, next += 4)
			printf(" %lu", (unsigned long)number(next) << 16 | number(next + 2));
		putchar('\n');
	} else if (type == 16) {
		printf("%s descriptive text", owner);
		while (at < end) {
			int n = answer[at++];
			printf(" \"");
			for (; n-- > 0 && at < end; at++)
				if (answer[at] == ' ')
					putchar(' ');
				else
					safe(answer[at]);
			putchar('"');
		}
		putchar('\n');
	}
}

static int look(const char *name, int type, int quiet)
{
	static const char *const errors[] = { "", "FORMERR", "SERVFAIL", "NXDOMAIN", "NOTIMP", "REFUSED" };
	int at, len = ask(name, type, &at), code, shown = 0;
	if (len < 0) {
		fflush(stdout);
		fprintf(stderr, "host: no answer from the name server\n");
		exit(1);
	}
	code = answer[3] & 15;
	if (code) {
		printf("Host %s not found: %d(%s)\n", name, code, code < 6 ? errors[code] : "ERROR");
		return -1;
	}
	for (int left = number(6); left > 0; left--) {
		char owner[256];
		int kind, size;
		at = name_at(at, len, owner);
		if (at < 0 || at + 10 > len)
			break;
		kind = number(at);
		size = number(at + 8);
		at += 10;
		if (at + size > len)
			break;
		if (!(quiet && kind == 5)) {
			record(owner, kind, at, size, len);
			shown++;
		}
		at += size;
	}
	if (!shown && !quiet) {
		for (size_t i = 0; i < sizeof types / sizeof *types; i++)
			if (types[i].type == type)
				printf("%s has no %s record\n", name, types[i].name);
		return 1;
	}
	return 0;
}

static void configured(void)
{
	FILE *f = fopen("/etc/resolv.conf", "r");
	char *line = NULL;
	size_t cap = 0;
	while (f && servers < 3 && getline(&line, &cap, f) > 0) {
		char *save, *p = strtok_r(line, " \t\r\n", &save);
		if (p && !strcmp(p, "nameserver") && (p = strtok_r(NULL, " \t\r\n", &save)) &&
		    inet_pton(AF_INET, p, &server[servers]) == 1)
			servers++;
	}
	free(line);
	if (f)
		fclose(f);
}

int main(int argc, char **argv)
{
	struct in_addr ip;
	const char *name;
	char reverse[64];
	int c, type = 0, r;
	while ((c = getopt(argc, argv, "t:")) != -1) {
		if (c != 't')
			goto usage;
		for (size_t i = 0; i < sizeof types / sizeof *types; i++)
			if (!strcasecmp(optarg, types[i].name))
				type = types[i].type;
		if (!type) {
			fprintf(stderr, "host: unknown record type: %s\n", optarg);
			return 1;
		}
	}
	if (argc - optind < 1 || argc - optind > 2)
		goto usage;
	name = argv[optind];
	if (argc - optind == 2) {
		struct addrinfo hints = { 0 }, *list;
		hints.ai_family = AF_INET;
		if ((r = getaddrinfo(argv[optind + 1], NULL, &hints, &list))) {
			fprintf(stderr, "host: %s: %s\n", argv[optind + 1], gai_strerror(r));
			return 1;
		}
		server[servers++] = ((struct sockaddr_in *)list->ai_addr)->sin_addr;
		freeaddrinfo(list);
	} else {
		configured();
	}
	if (!servers) {
		fprintf(stderr, "host: no name server in /etc/resolv.conf\n");
		return 1;
	}
	if (inet_pton(AF_INET, name, &ip) == 1 && (!type || type == 12)) {
		unsigned char *b = (unsigned char *)&ip;
		snprintf(reverse, sizeof reverse, "%d.%d.%d.%d.in-addr.arpa", b[3], b[2], b[1], b[0]);
		name = reverse;
		type = 12;
	}
	if (type)
		return look(name, type, 0) != 0;
	if (look(name, 1, 0) < 0)
		return 1;
	look(name, 28, 1);
	look(name, 15, 1);
	return 0;
usage:
	fprintf(stderr, "usage: host [-t TYPE] NAME|ADDRESS [SERVER]\n");
	return 1;
}
