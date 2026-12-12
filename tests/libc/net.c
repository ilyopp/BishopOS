#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void pton(const char *s)
{
	struct in_addr a;
	char out[INET_ADDRSTRLEN];
	int r = inet_pton(AF_INET, s, &a);
	printf("pton %-18s %d %s\n", s, r, r == 1 ? inet_ntop(AF_INET, &a, out, sizeof out) : "-");
}

static void gai(const char *node, const char *serv, int flags, int socktype)
{
	struct addrinfo h = { 0 }, *r, *p;
	char out[INET_ADDRSTRLEN];
	int e;
	h.ai_flags = flags;
	h.ai_socktype = socktype;
	e = getaddrinfo(node, serv, &h, &r);
	printf("gai %s %s:", node ? node : "(null)", serv ? serv : "(null)");
	if (e) {
		printf(" %s\n", gai_strerror(e));
		return;
	}
	for (p = r; p; p = p->ai_next) {
		struct sockaddr_in *sa = (struct sockaddr_in *)p->ai_addr;
		printf(" %s:%d/%d/%d", inet_ntop(AF_INET, &sa->sin_addr, out, sizeof out), ntohs(sa->sin_port), p->ai_socktype,
		       p->ai_protocol);
	}
	printf("\n");
	freeaddrinfo(r);
}

int main(void)
{
	static const char *addrs[] = { "1.2.3.4", "255.255.255.255", "0.0.0.0", "256.1.1.1", "1.2.3", "1.2.3.4.5",
				       "01.2.3.4", "1..2.3", " 1.2.3.4", "1.2.3.4 ", "10.0.2.15", "", 0 };
	char buf[64], *save, *tok, line[] = "  a,b;;c ,  ";
	struct sockaddr_in sa = { 0 }, from;
	socklen_t len = sizeof sa;
	struct pollfd p;
	int i, u, v, l, c, s;
	for (i = 0; addrs[i]; i++)
		pton(addrs[i]);
	printf("htons %04x htonl %08x ntohs %04x\n", htons(0x1234), htonl(0x12345678), ntohs(htons(80)));
	printf("inet_addr %08x bad %08x\n", ntohl(inet_addr("192.168.1.2")), inet_addr("x"));
	for (tok = strtok_r(line, " ,;", &save); tok; tok = strtok_r(NULL, " ,;", &save))
		printf("tok [%s]\n", tok);
	gai("10.1.2.3", "80", 0, 0);
	gai("10.1.2.3", "http", 0, SOCK_STREAM);
	gai(NULL, "8080", AI_PASSIVE, SOCK_DGRAM);
	gai(NULL, "8080", 0, SOCK_DGRAM);
	gai("10.1.2.3", "nosuch", 0, 0);
	gai("10.1.2.3", "70000", 0, 0);
	gai("not.numeric", NULL, AI_NUMERICHOST, 0);
	gai("10.1.2.3", "http", AI_NUMERICSERV, 0);

	u = socket(AF_INET, SOCK_DGRAM, 0);
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(u, (struct sockaddr *)&sa, sizeof sa) || getsockname(u, (struct sockaddr *)&sa, &len))
		perror("udp bind");
	v = socket(AF_INET, SOCK_DGRAM, 0);
	sendto(v, "ping", 4, 0, (struct sockaddr *)&sa, sizeof sa);
	p.fd = u;
	p.events = POLLIN;
	printf("poll %d\n", poll(&p, 1, 1000));
	len = sizeof from;
	i = recvfrom(u, buf, sizeof buf, 0, (struct sockaddr *)&from, &len);
	printf("udp %d %.*s from %s\n", i, i, buf, inet_ntoa(from.sin_addr));

	l = socket(AF_INET, SOCK_STREAM, 0);
	i = 1;
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &i, sizeof i);
	sa.sin_port = 0;
	len = sizeof sa;
	if (bind(l, (struct sockaddr *)&sa, sizeof sa) || listen(l, 1) || getsockname(l, (struct sockaddr *)&sa, &len))
		perror("tcp listen");
	c = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(c, (struct sockaddr *)&sa, sizeof sa))
		perror("connect");
	s = accept(l, NULL, NULL);
	send(c, "hello", 5, 0);
	shutdown(c, SHUT_WR);
	i = recv(s, buf, sizeof buf, 0);
	printf("tcp %d %.*s eof %d\n", i, i, buf, (int)recv(s, buf, sizeof buf, 0));
	len = sizeof i;
	getsockopt(s, SOL_SOCKET, SO_ERROR, &i, &len);
	printf("so_error %d\n", i);
	close(u);
	close(v);
	close(l);
	close(c);
	close(s);
	return 0;
}
