#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "syscall.h"

#define SYS_poll 7
#define SYS_socket 41
#define SYS_connect 42
#define SYS_accept 43
#define SYS_sendto 44
#define SYS_recvfrom 45
#define SYS_recvmsg 47
#define SYS_shutdown 48
#define SYS_bind 49
#define SYS_listen 50
#define SYS_getsockname 51
#define SYS_getpeername 52
#define SYS_setsockopt 54
#define SYS_getsockopt 55

int socket(int domain, int type, int proto)
{
	return syscall3(SYS_socket, domain, type, proto);
}

int bind(int fd, const struct sockaddr *a, socklen_t l)
{
	return syscall3(SYS_bind, fd, a, l);
}

int connect(int fd, const struct sockaddr *a, socklen_t l)
{
	return syscall3(SYS_connect, fd, a, l);
}

int listen(int fd, int backlog)
{
	return syscall2(SYS_listen, fd, backlog);
}

int accept(int fd, struct sockaddr *a, socklen_t *l)
{
	return syscall3(SYS_accept, fd, a, l);
}

ssize_t sendto(int fd, const void *b, size_t n, int flags, const struct sockaddr *a, socklen_t l)
{
	return syscall6(SYS_sendto, fd, b, n, flags, a, l);
}

ssize_t recvfrom(int fd, void *b, size_t n, int flags, struct sockaddr *a, socklen_t *l)
{
	return syscall6(SYS_recvfrom, fd, b, n, flags, a, l);
}

ssize_t recvmsg(int fd, struct msghdr *m, int flags)
{
	return syscall3(SYS_recvmsg, fd, m, flags);
}

ssize_t send(int fd, const void *b, size_t n, int flags)
{
	return sendto(fd, b, n, flags, NULL, 0);
}

ssize_t recv(int fd, void *b, size_t n, int flags)
{
	return recvfrom(fd, b, n, flags, NULL, NULL);
}

int setsockopt(int fd, int level, int opt, const void *v, socklen_t l)
{
	return syscall5(SYS_setsockopt, fd, level, opt, v, l);
}

int getsockopt(int fd, int level, int opt, void *v, socklen_t *l)
{
	return syscall5(SYS_getsockopt, fd, level, opt, v, l);
}

int getsockname(int fd, struct sockaddr *a, socklen_t *l)
{
	return syscall3(SYS_getsockname, fd, a, l);
}

int getpeername(int fd, struct sockaddr *a, socklen_t *l)
{
	return syscall3(SYS_getpeername, fd, a, l);
}

int shutdown(int fd, int how)
{
	return syscall2(SYS_shutdown, fd, how);
}

int poll(struct pollfd *fds, nfds_t n, int timeout)
{
	return syscall3(SYS_poll, fds, n, timeout);
}

int inet_pton(int af, const char *s, void *dst)
{
	unsigned char b[4];
	int i;
	if (af != AF_INET) {
		errno = EAFNOSUPPORT;
		return -1;
	}
	for (i = 0; i < 4; i++) {
		unsigned v = 0;
		int digits = 0;
		while (isdigit((unsigned char)*s)) {
			if (digits && v == 0)
				return 0;
			v = v * 10 + (*s++ - '0');
			if (++digits > 3 || v > 255)
				return 0;
		}
		if (!digits || (i < 3 && *s++ != '.'))
			return 0;
		b[i] = v;
	}
	if (*s)
		return 0;
	memcpy(dst, b, 4);
	return 1;
}

static const char *show6(const unsigned char *b, char *dst, socklen_t size)
{
	char buf[INET6_ADDRSTRLEN], *p = buf;
	int word[8], best = -1, len = 1, i, k;
	for (i = 0; i < 8; i++)
		word[i] = b[2 * i] << 8 | b[2 * i + 1];
	for (i = 0; i < 8; i = k + 1) {
		for (k = i; k < 8 && !word[k]; k++)
			;
		if (k - i > len) {
			best = i;
			len = k - i;
		}
	}
	if (best == 0 && (len == 5 && word[5] == 0xffff)) {
		snprintf(buf, sizeof buf, "::ffff:%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
	} else {
		for (i = 0; i < 8; i++) {
			if (i == best) {
				p += sprintf(p, "::");
				i += len - 1;
				continue;
			}
			p += sprintf(p, i && (best < 0 || i != best + len) ? ":%x" : "%x", word[i]);
		}
	}
	if (strlen(buf) >= size) {
		errno = ENOSPC;
		return NULL;
	}
	return strcpy(dst, buf);
}

const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
	const unsigned char *b = src;
	if (af == AF_INET6)
		return show6(b, dst, size);
	if (af != AF_INET) {
		errno = EAFNOSUPPORT;
		return NULL;
	}
	if ((socklen_t)snprintf(dst, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]) >= size) {
		errno = ENOSPC;
		return NULL;
	}
	return dst;
}

in_addr_t inet_addr(const char *s)
{
	struct in_addr a;
	return inet_pton(AF_INET, s, &a) == 1 ? a.s_addr : INADDR_BROADCAST;
}

char *inet_ntoa(struct in_addr a)
{
	static char buf[INET_ADDRSTRLEN];
	return (char *)inet_ntop(AF_INET, &a, buf, sizeof buf);
}

unsigned if_nametoindex(const char *name)
{
	struct ifreq r;
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), ok;
	if (fd < 0)
		return 0;
	memset(&r, 0, sizeof r);
	strncpy(r.ifr_name, name, IFNAMSIZ - 1);
	ok = ioctl(fd, SIOCGIFINDEX, &r);
	close(fd);
	return ok < 0 ? 0 : r.ifr_ifindex;
}

const char *gai_strerror(int e)
{
	switch (e) {
	case EAI_BADFLAGS:
		return "Bad value for ai_flags";
	case EAI_NONAME:
		return "Name or service not known";
	case EAI_AGAIN:
		return "Temporary failure in name resolution";
	case EAI_FAIL:
		return "Non-recoverable failure in name resolution";
	case EAI_FAMILY:
		return "ai_family not supported";
	case EAI_SOCKTYPE:
		return "ai_socktype not supported";
	case EAI_SERVICE:
		return "Servname not supported for ai_socktype";
	case EAI_MEMORY:
		return "Memory allocation failure";
	case EAI_SYSTEM:
		return "System error";
	}
	return "Unknown error";
}

void freeaddrinfo(struct addrinfo *ai)
{
	while (ai) {
		struct addrinfo *next = ai->ai_next;
		free(ai);
		ai = next;
	}
}

#define MAXADDR 16

static int hosts_lookup(const char *name, struct in_addr *out)
{
	FILE *f = fopen("/etc/hosts", "r");
	char *line = NULL;
	size_t cap = 0;
	int n = 0;
	if (!f)
		return 0;
	while (n < MAXADDR && getline(&line, &cap, f) > 0) {
		char *p = strchr(line, '#'), *tok, *save;
		struct in_addr a;
		if (p)
			*p = 0;
		tok = strtok_r(line, " \t\r\n", &save);
		if (!tok || inet_pton(AF_INET, tok, &a) != 1)
			continue;
		while ((tok = strtok_r(NULL, " \t\r\n", &save)))
			if (!strcasecmp(tok, name)) {
				out[n++] = a;
				break;
			}
	}
	free(line);
	fclose(f);
	return n;
}

static int nameservers(struct in_addr *ns)
{
	FILE *f = fopen("/etc/resolv.conf", "r");
	char *line = NULL;
	size_t cap = 0;
	int n = 0;
	if (!f)
		return 0;
	while (n < 3 && getline(&line, &cap, f) > 0) {
		char *save, *tok = strtok_r(line, " \t\r\n", &save);
		if (tok && !strcmp(tok, "nameserver") && (tok = strtok_r(NULL, " \t\r\n", &save)) &&
		    inet_pton(AF_INET, tok, &ns[n]) == 1)
			n++;
	}
	free(line);
	fclose(f);
	return n;
}

static int encode_name(const char *name, unsigned char *q)
{
	int len = 0;
	size_t total = strlen(name);
	if (total && name[total - 1] == '.')
		total--;
	if (!total || total > 253)
		return -1;
	while (total) {
		const char *dot = memchr(name, '.', total);
		size_t l = dot ? (size_t)(dot - name) : total;
		if (!l || l > 63)
			return -1;
		q[len++] = l;
		memcpy(q + len, name, l);
		len += l;
		name += l;
		total -= l;
		if (dot) {
			name++;
			total--;
		}
	}
	q[len++] = 0;
	return len;
}

static int skip_name(const unsigned char *m, int len, int p)
{
	while (p < len) {
		if (!m[p])
			return p + 1;
		if ((m[p] & 0xc0) == 0xc0)
			return p + 2 <= len ? p + 2 : -1;
		if (m[p] & 0xc0)
			return -1;
		p += m[p] + 1;
	}
	return -1;
}

static int same_question(const unsigned char *a, const unsigned char *b, int len)
{
	int i;
	for (i = 0; i < len; i++)
		if (tolower(a[i]) != tolower(b[i]))
			return 0;
	return 1;
}

static int dns_query(const char *name, struct in_addr *out)
{
	struct in_addr ns[3];
	unsigned char q[300], r[1500];
	int nns = nameservers(ns), qlen, round, n = 0, result = EAI_AGAIN;
	int fd;
	unsigned short id;
	if (!nns)
		return EAI_FAIL;
	qlen = encode_name(name, q + 12);
	if (qlen < 0)
		return EAI_NONAME;
	{
		int rnd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
		if (rnd < 0 || read(rnd, &id, 2) != 2)
			id = (unsigned short)(time(NULL) ^ getpid());
		if (rnd >= 0)
			close(rnd);
	}
	q[0] = id >> 8;
	q[1] = id;
	q[2] = 1;
	q[3] = 0;
	q[4] = 0;
	q[5] = 1;
	memset(q + 6, 0, 6);
	q[12 + qlen] = 0;
	q[13 + qlen] = 1;
	q[14 + qlen] = 0;
	q[15 + qlen] = 1;
	qlen += 16;
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return EAI_SYSTEM;
	for (round = 0; round < 2; round++) {
		int s;
		for (s = 0; s < nns; s++) {
			struct sockaddr_in to = { 0 }, from;
			struct pollfd pfd;
			struct timespec start, now;
			to.sin_family = AF_INET;
			to.sin_port = htons(53);
			to.sin_addr = ns[s];
			if (sendto(fd, q, qlen, 0, (struct sockaddr *)&to, sizeof to) < 0)
				continue;
			clock_gettime(CLOCK_MONOTONIC, &start);
			for (;;) {
				socklen_t fl = sizeof from;
				int len, wait, p, an, i, rcode;
				clock_gettime(CLOCK_MONOTONIC, &now);
				wait = 2000 - (int)((now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000);
				if (wait <= 0)
					break;
				pfd.fd = fd;
				pfd.events = POLLIN;
				if (poll(&pfd, 1, wait) <= 0)
					break;
				len = recvfrom(fd, r, sizeof r, 0, (struct sockaddr *)&from, &fl);
				if (len < qlen || from.sin_addr.s_addr != ns[s].s_addr || from.sin_port != htons(53) ||
				    r[0] != q[0] || r[1] != q[1] || !(r[2] & 0x80) || r[4] || r[5] != 1 ||
				    !same_question(r + 12, q + 12, qlen - 12))
					continue;
				rcode = r[3] & 15;
				if (rcode == 3) {
					close(fd);
					return EAI_NONAME;
				}
				if (rcode) {
					result = EAI_FAIL;
					break;
				}
				an = r[6] << 8 | r[7];
				p = qlen;
				for (i = 0; i < an && n < MAXADDR; i++) {
					int type, cls, rdlen;
					p = skip_name(r, len, p);
					if (p < 0 || p + 10 > len)
						break;
					type = r[p] << 8 | r[p + 1];
					cls = r[p + 2] << 8 | r[p + 3];
					rdlen = r[p + 8] << 8 | r[p + 9];
					p += 10;
					if (p + rdlen > len)
						break;
					if (type == 1 && cls == 1 && rdlen == 4)
						memcpy(&out[n++], r + p, 4);
					p += rdlen;
				}
				close(fd);
				return n ? n : EAI_NONAME;
			}
		}
	}
	close(fd);
	return result;
}

static int service_port(const char *serv, int flags)
{
	static const struct {
		const char *name;
		int port;
	} known[] = { { "http", 80 }, { "https", 443 }, { "domain", 53 }, { "ftp", 21 }, { "ssh", 22 } };
	char *end;
	long v;
	size_t i;
	if (!serv)
		return 0;
	v = strtol(serv, &end, 10);
	if (*serv && !*end)
		return v >= 0 && v <= 65535 ? (int)v : -1;
	if (flags & AI_NUMERICSERV)
		return -2;
	for (i = 0; i < sizeof known / sizeof *known; i++)
		if (!strcmp(serv, known[i].name))
			return known[i].port;
	return -1;
}

int getaddrinfo(const char *node, const char *serv, const struct addrinfo *hints, struct addrinfo **res)
{
	struct in_addr addrs[MAXADDR];
	int flags = hints ? hints->ai_flags : 0, family = hints ? hints->ai_family : AF_UNSPEC;
	int socktype = hints ? hints->ai_socktype : 0, proto = hints ? hints->ai_protocol : 0;
	int n, port, i, t, types[2], ntypes = 0;
	struct addrinfo *head = NULL, **tail = &head;
	*res = NULL;
	if (family != AF_UNSPEC && family != AF_INET)
		return EAI_FAMILY;
	if (!node && !serv)
		return EAI_NONAME;
	port = service_port(serv, flags);
	if (port < 0)
		return port == -2 ? EAI_NONAME : EAI_SERVICE;
	if (!node) {
		addrs[0].s_addr = htonl(flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK);
		n = 1;
	} else if (inet_pton(AF_INET, node, &addrs[0]) == 1) {
		n = 1;
	} else if (flags & AI_NUMERICHOST) {
		return EAI_NONAME;
	} else if ((n = hosts_lookup(node, addrs)) == 0) {
		if (!strcasecmp(node, "localhost")) {
			addrs[0].s_addr = htonl(INADDR_LOOPBACK);
			n = 1;
		} else {
			n = dns_query(node, addrs);
			if (n < 0)
				return n;
		}
	}
	if (socktype)
		types[ntypes++] = socktype;
	else {
		types[ntypes++] = SOCK_STREAM;
		types[ntypes++] = SOCK_DGRAM;
	}
	for (i = 0; i < n; i++)
		for (t = 0; t < ntypes; t++) {
			struct {
				struct addrinfo ai;
				struct sockaddr_in sa;
			} *e = calloc(1, sizeof *e);
			if (!e) {
				freeaddrinfo(head);
				return EAI_MEMORY;
			}
			e->sa.sin_family = AF_INET;
			e->sa.sin_port = htons(port);
			e->sa.sin_addr = addrs[i];
			e->ai.ai_family = AF_INET;
			e->ai.ai_socktype = types[t];
			e->ai.ai_protocol = proto ? proto : types[t] == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
			e->ai.ai_addrlen = sizeof e->sa;
			e->ai.ai_addr = (struct sockaddr *)&e->sa;
			*tail = &e->ai;
			tail = &e->ai.ai_next;
		}
	*res = head;
	return 0;
}
