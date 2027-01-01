#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct flow {
	char data[65536];
	size_t from, to;
	int open;
};

static int listening, again, udp, scan, verbose, half, deaf, wait = -1;
static struct flow in, out;

static void fail(const char *what)
{
	fprintf(stderr, "nc: %s: %s\n", what, strerror(errno));
	exit(1);
}

static struct sockaddr_in address(const char *host, int port)
{
	struct addrinfo hints = { 0 }, *list;
	struct sockaddr_in a = { 0 };
	int e;
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = INADDR_ANY;
	if (host) {
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		if ((e = getaddrinfo(host, NULL, &hints, &list))) {
			fprintf(stderr, "nc: %s: %s\n", host, gai_strerror(e));
			exit(1);
		}
		memcpy(&a, list->ai_addr, sizeof a);
		freeaddrinfo(list);
	}
	a.sin_port = htons(port);
	return a;
}

static int ready(struct pollfd *p, int n, int limit)
{
	int r;
	while ((r = poll(p, n, limit)) < 0 && errno == EINTR)
		;
	if (r < 0)
		fail("poll");
	return r;
}

static int relay(int fd)
{
	in.from = in.to = out.from = out.to = 0;
	in.open = !deaf;
	out.open = 1;
	for (;;) {
		struct pollfd p[3] = { { -1, 0, 0 }, { fd, 0, 0 }, { -1, POLLOUT, 0 } };
		ssize_t n;
		if (in.open && in.from == in.to) {
			p[0].fd = 0;
			p[0].events = POLLIN;
		}
		if (in.from < in.to)
			p[1].events |= POLLOUT;
		if (out.open && out.from == out.to)
			p[1].events |= POLLIN;
		if (!p[1].events)
			p[1].fd = -1;
		if (out.from < out.to)
			p[2].fd = 1;
		if (!out.open && out.from == out.to && ((!in.open && in.from == in.to) || isatty(0)))
			return 0;
		if (!ready(p, 3, wait < 0 ? -1 : wait * 1000))
			return udp ? 0 : 1;
		if (p[0].revents) {
			n = read(0, in.data, 16384);
			if (n > 0) {
				in.from = 0;
				in.to = n;
			} else {
				in.open = 0;
				if (half && !udp)
					shutdown(fd, 1);
			}
		}
		if (p[1].fd >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR)) && (p[1].events & POLLIN)) {
			n = recv(fd, out.data, sizeof out.data, MSG_DONTWAIT);
			if (n > 0 || (udp && !n)) {
				out.from = 0;
				out.to = n;
			} else if (!n) {
				out.open = 0;
			} else if (errno != EAGAIN && errno != EINTR) {
				fail("receive");
			}
		}
		if (in.from < in.to && (p[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
			n = send(fd, in.data + in.from, in.to - in.from, MSG_DONTWAIT | MSG_NOSIGNAL);
			if (n >= 0)
				in.from += n;
			else if (errno == EPIPE && !out.open)
				return 0;
			else if (errno != EAGAIN && errno != EINTR)
				fail("send");
		}
		if (p[2].revents) {
			size_t left = out.to - out.from;
			n = write(1, out.data + out.from, left < 4096 ? left : 4096);
			if (n >= 0)
				out.from += n;
			else if (errno != EAGAIN && errno != EINTR)
				fail("write");
		}
	}
}

static int make(const char *source, int port)
{
	int fd = socket(AF_INET, (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC, 0), one = 1;
	struct sockaddr_in a;
	if (fd < 0)
		fail("socket");
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (source || port) {
		a = address(source, port);
		if (bind(fd, (struct sockaddr *)&a, sizeof a))
			fail("bind");
	}
	return fd;
}

static int serve(const char *host, int port)
{
	int fd = make(host, port), status = 0;
	if (!udp && listen(fd, 8))
		fail("listen");
	if (verbose)
		fprintf(stderr, "Listening on %s %d\n", host ? host : "0.0.0.0", port);
	do {
		struct sockaddr_in peer;
		socklen_t len = sizeof peer;
		int c;
		if (udp) {
			char byte;
			while ((c = recvfrom(fd, &byte, 1, MSG_PEEK, (struct sockaddr *)&peer, &len)) < 0 && errno == EINTR)
				;
			if (c < 0 || connect(fd, (struct sockaddr *)&peer, len))
				fail("receive");
			c = fd;
		} else {
			while ((c = accept(fd, (struct sockaddr *)&peer, &len)) < 0 && (errno == EINTR || errno == ECONNABORTED))
				;
			if (c < 0)
				fail("accept");
		}
		if (verbose)
			fprintf(stderr, "Connection from %s %d\n", inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));
		status = relay(c);
		close(c);
		if (udp && again)
			fd = make(host, port);
	} while (again);
	return status;
}

static int reach(int fd, struct sockaddr_in *a)
{
	struct pollfd p = { fd, POLLOUT, 0 };
	int flags = fcntl(fd, F_GETFL), e = 0;
	socklen_t len = sizeof e;
	fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	if (connect(fd, (struct sockaddr *)a, sizeof *a)) {
		if (errno != EINPROGRESS)
			return -1;
		if (!ready(&p, 1, wait < 0 ? -1 : wait * 1000)) {
			errno = ETIMEDOUT;
			return -1;
		}
		getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len);
		if (e) {
			errno = e;
			return -1;
		}
	}
	fcntl(fd, F_SETFL, flags);
	if (udp && scan) {
		p.events = POLLIN;
		if (send(fd, "", 1, 0) < 0 || (ready(&p, 1, 1000) && recv(fd, &e, 1, MSG_DONTWAIT) < 0))
			return -1;
	}
	return 0;
}

static int port_number(const char *s, char **end)
{
	long n = strtol(s, end, 10);
	if (!isdigit((unsigned char)*s) || n < 1 || n > 65535) {
		fprintf(stderr, "nc: invalid port: %s\n", s);
		exit(1);
	}
	return n;
}

int main(int argc, char **argv)
{
	const char *source = NULL, *host = NULL;
	char *end;
	int c, local = 0, first, last, status = 1;
	while ((c = getopt(argc, argv, "dklnNp:s:uvw:z")) != -1)
		switch (c) {
		case 'd': deaf = 1; break;
		case 'k': again = 1; break;
		case 'l': listening = 1; break;
		case 'n': break;
		case 'N': half = 1; break;
		case 'p':
			local = port_number(optarg, &end);
			if (*end)
				goto usage;
			break;
		case 's': source = optarg; break;
		case 'u': udp = 1; break;
		case 'v': verbose++; break;
		case 'w':
			wait = strtol(optarg, &end, 10);
			if (*end || end == optarg || wait < 1 || wait > 1000000)
				goto usage;
			break;
		case 'z': scan = 1; break;
		default: goto usage;
		}
	argv += optind;
	argc -= optind;
	if (listening) {
		if (scan || argc > 2 || (argc && local) || (!argc && !local))
			goto usage;
		if (argc) {
			local = port_number(argv[argc - 1], &end);
			if (*end)
				goto usage;
		}
		return serve(argc == 2 ? argv[0] : source, local);
	}
	if (argc != 2 || again)
		goto usage;
	host = argv[0];
	first = last = port_number(argv[1], &end);
	if (*end == '-')
		last = port_number(end + 1, &end);
	if (*end || last < first || (last > first && !scan))
		goto usage;
	{
		struct sockaddr_in a = address(host, 0);
		for (int port = first; port <= last; port++) {
			int fd = make(source, local);
			a.sin_port = htons(port);
			if (reach(fd, &a)) {
				if (verbose || !scan)
					fprintf(stderr, "nc: connect to %s port %d (%s) failed: %s\n", host, port,
						udp ? "udp" : "tcp", strerror(errno));
				close(fd);
				continue;
			}
			status = 0;
			if (verbose)
				fprintf(stderr, "Connection to %s %d port [%s] succeeded!\n", host, port, udp ? "udp" : "tcp");
			if (!scan)
				return relay(fd);
			close(fd);
		}
	}
	return status;
usage:
	fprintf(stderr, "usage: nc [-dnNuvz] [-p PORT] [-s ADDRESS] [-w SECONDS] HOST PORT[-PORT]\n"
		"       nc -l [-dkNuv] [-w SECONDS] [ADDRESS] PORT\n");
	return 1;
}
