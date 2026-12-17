#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FIRST_PORT 33434
#define MOST 10

struct report {
	uint32_t error;
	uint8_t origin, type, code, pad;
	uint32_t info, data;
	struct sockaddr_in from;
};

struct probe {
	double sent, back;
	struct in_addr from;
	int type, code, done;
};

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static void collect(int fd, struct probe *p, int count, int base)
{
	for (;;) {
		char data[256], extra[512];
		struct sockaddr_in to;
		struct iovec v = { data, sizeof data };
		struct msghdr m = { &to, sizeof to, &v, 1, extra, sizeof extra, 0 };
		if (recvmsg(fd, &m, MSG_ERRQUEUE | MSG_DONTWAIT) < 0)
			return;
		for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
			struct report r;
			int i = ntohs(to.sin_port) - base;
			if (c->cmsg_level != IPPROTO_IP || c->cmsg_type != IP_RECVERR ||
			    c->cmsg_len < sizeof *c + sizeof r)
				continue;
			memcpy(&r, CMSG_DATA(c), sizeof r);
			if (r.origin != 2 || i < 0 || i >= count || p[i].done)
				continue;
			p[i].done = 1;
			p[i].back = now();
			p[i].from = r.from.sin_addr;
			p[i].type = r.type;
			p[i].code = r.code;
		}
	}
}

static long number(const char *s, long low, long high)
{
	char *end;
	long n = strtol(s, &end, 10);
	if (!isdigit((unsigned char)*s) || *end || n < low || n > high) {
		fprintf(stderr, "traceroute: invalid number: %s\n", s);
		exit(1);
	}
	return n;
}

int main(int argc, char **argv)
{
	struct addrinfo hints = { 0 }, *list;
	struct sockaddr_in to;
	char data[32] = { 0 };
	int c, fd, on = 1, hops = 30, count = 3, first = 1, over = 0, port = FIRST_PORT;
	double limit = 3000;
	while ((c = getopt(argc, argv, "f:m:nq:w:")) != -1)
		switch (c) {
		case 'f': first = number(optarg, 1, 255); break;
		case 'm': hops = number(optarg, 1, 255); break;
		case 'n': break;
		case 'q': count = number(optarg, 1, MOST); break;
		case 'w': limit = number(optarg, 1, 60) * 1000.0; break;
		default: goto usage;
		}
	if (argc - optind != 1)
		goto usage;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if ((c = getaddrinfo(argv[optind], NULL, &hints, &list))) {
		fprintf(stderr, "traceroute: %s: %s\n", argv[optind], gai_strerror(c));
		return 1;
	}
	memcpy(&to, list->ai_addr, sizeof to);
	freeaddrinfo(list);
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || setsockopt(fd, IPPROTO_IP, IP_RECVERR, &on, sizeof on)) {
		perror("traceroute: socket");
		return 1;
	}
	printf("traceroute to %s (%s), %d hops max\n", argv[optind], inet_ntoa(to.sin_addr), hops);
	for (int hop = first; hop <= hops && !over; hop++) {
		struct probe p[MOST] = { 0 };
		struct in_addr last = { 0 };
		int left = count, base = port;
		double end;
		setsockopt(fd, IPPROTO_IP, IP_TTL, &hop, sizeof hop);
		printf("%2d ", hop);
		fflush(stdout);
		for (int i = 0; i < count; i++) {
			to.sin_port = htons(port++);
			p[i].sent = now();
			if (sendto(fd, data, sizeof data, 0, (struct sockaddr *)&to, sizeof to) < 0 &&
			    sendto(fd, data, sizeof data, 0, (struct sockaddr *)&to, sizeof to) < 0 && errno != EHOSTUNREACH &&
			    errno != ECONNREFUSED) {
				putchar('\n');
				fflush(stdout);
				perror("traceroute: send");
				return 1;
			}
		}
		for (end = now() + limit; left && now() < end;) {
			struct pollfd w = { fd, 0, 0 };
			poll(&w, 1, (int)(end - now()) + 1);
			collect(fd, p, count, base);
			left = 0;
			for (int i = 0; i < count; i++)
				left += !p[i].done;
		}
		for (int i = 0; i < count; i++) {
			if (!p[i].done) {
				printf(" *");
				continue;
			}
			if (p[i].from.s_addr != last.s_addr)
				printf(" %s", inet_ntoa(p[i].from));
			last = p[i].from;
			printf("  %.3f ms", p[i].back - p[i].sent);
			if (p[i].type == 3) {
				over = 1;
				if (p[i].code != 3)
					printf(p[i].code == 0 ? " !N" : p[i].code == 1 ? " !H" : p[i].code == 13 ? " !X" : " !%d", p[i].code);
			}
		}
		putchar('\n');
		fflush(stdout);
	}
	return 0;
usage:
	fprintf(stderr, "usage: traceroute [-n] [-f FIRST] [-m HOPS] [-q PROBES] [-w SECONDS] HOST\n");
	return 1;
}
