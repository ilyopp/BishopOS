#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <tls.h>
#include <unistd.h>

static int quiet, insecure, timeout_ms = 30000;
static unsigned long long max_size, written;
static struct tls *conn;
static struct x509_store roots;
static char buf[65536];
static size_t blen, bpos;

static void fail(int code, const char *a, const char *b)
{
	dprintf(2, "wget: %s%s%s\n", a, b ? ": " : "", b ? b : "");
	exit(code);
}

static int fill(int fd)
{
	ssize_t n;
	if (bpos < blen)
		return 1;
	n = conn ? tls_read(conn, buf, sizeof buf) : read(fd, buf, sizeof buf);
	if (n < 0 && conn)
		fail(4, "read", errno == EAGAIN ? "timed out" : tls_error(conn));
	if (n < 0)
		fail(4, "read", errno == EAGAIN ? "timed out" : strerror(errno));
	bpos = 0;
	blen = n;
	return n > 0;
}

static int get_line(int fd, char *line, size_t size)
{
	size_t n = 0;
	for (;;) {
		char c;
		if (!fill(fd))
			return n ? (int)n : -1;
		c = buf[bpos++];
		if (c == '\n')
			break;
		if (n + 1 < size)
			line[n++] = c;
	}
	if (n && line[n - 1] == '\r')
		n--;
	line[n] = 0;
	return n;
}

static void put(int out, const char *p, size_t n)
{
	written += n;
	if (max_size && written > max_size)
		fail(5, "file larger than the size allowed by --max-size", NULL);
	while (n) {
		ssize_t w = write(out, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			fail(3, "write", strerror(errno));
		}
		p += w;
		n -= w;
	}
}

static unsigned long long copy(int fd, int out, unsigned long long want, int bounded)
{
	unsigned long long done = 0;
	while (!bounded || done < want) {
		size_t n;
		if (!fill(fd)) {
			if (bounded)
				fail(4, "connection closed early", NULL);
			break;
		}
		n = blen - bpos;
		if (bounded && n > want - done)
			n = want - done;
		put(out, buf + bpos, n);
		bpos += n;
		done += n;
	}
	return done;
}

static int connect_to(const char *host, const char *port)
{
	struct addrinfo hints = { 0 }, *res, *ai;
	int fd = -1, e;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if ((e = getaddrinfo(host, port, &hints, &res)))
		fail(4, host, gai_strerror(e));
	for (ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
		if (fd < 0)
			continue;
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
			break;
		e = errno;
		close(fd);
		fd = -1;
		errno = e;
	}
	freeaddrinfo(res);
	if (fd < 0)
		fail(4, host, strerror(errno));
	return fd;
}

static void split(char *url, char **host, char **port, char **path, int *secure)
{
	char *p;
	*secure = 0;
	if (!strncasecmp(url, "https://", 8)) {
		url += 8;
		*secure = 1;
	} else if (!strncasecmp(url, "http://", 7))
		url += 7;
	else if (strstr(url, "://"))
		fail(1, url, "unsupported scheme");
	*host = url;
	p = url + strcspn(url, "/?#");
	*path = *p == '/' ? p + 1 : p;
	if (*p == '/')
		*p = 0;
	else if (*p) {
		memmove(p + 1, p, strlen(p) + 1);
		*p = 0;
		*path = p + 1;
	}
	if ((*path)[strcspn(*path, "#")])
		(*path)[strcspn(*path, "#")] = 0;
	*port = *secure ? "443" : "80";
	if ((p = strchr(*host, ':'))) {
		*p = 0;
		*port = p + 1;
	}
	if (!**host)
		fail(1, "invalid URL", NULL);
}

static const char *default_name(const char *path)
{
	static char name[256];
	const char *end = path + strcspn(path, "?"), *s = end;
	while (s > path && s[-1] != '/')
		s--;
	if (s == end || end - s >= (long)sizeof name || (end - s == 2 && !memcmp(s, "..", 2)) || (end - s == 1 && *s == '.'))
		return "index.html";
	memcpy(name, s, end - s);
	name[end - s] = 0;
	return name;
}

struct reply {
	int status, chunked;
	long long length;
	char location[2048];
};

static const char *read_options(char **argv, const char **out_name)
{
	const char *url = NULL;
	char *end;
	for (argv++; *argv; argv++) {
		const char *a = *argv;
		if (!strcmp(a, "-q") || !strcmp(a, "--quiet"))
			quiet = 1;
		else if (!strcmp(a, "-O") && argv[1])
			*out_name = *++argv;
		else if (!strncmp(a, "-O", 2) && a[2])
			*out_name = a + 2;
		else if (!strncmp(a, "--output-document=", 18))
			*out_name = a + 18;
		else if (!strcmp(a, "--no-check-certificate"))
			insecure = 1;
		else if (!strcmp(a, "-T") && argv[1])
			timeout_ms = atoi(*++argv) * 1000;
		else if (!strncmp(a, "--max-size=", 11)) {
			max_size = strtoull(a + 11, &end, 10);
			if (!max_size || *end)
				fail(2, "--max-size needs a positive number of bytes", NULL);
		} else if (a[0] == '-' && a[1])
			fail(2, "usage: wget [-q] [-O FILE] [-T SECONDS] [--max-size=BYTES] [--no-check-certificate] URL", NULL);
		else if (url)
			fail(2, "only one URL is supported", NULL);
		else
			url = a;
	}
	if (!url)
		fail(2, "usage: wget [-q] [-O FILE] [-T SECONDS] URL", NULL);
	if (timeout_ms <= 0)
		timeout_ms = 30000;
	return url;
}

static int open_connection(const char *host, const char *port, int secure)
{
	struct timeval tv = { timeout_ms / 1000, timeout_ms % 1000 * 1000 };
	char err[200];
	int fd;
	if (!quiet)
		dprintf(2, "Connecting to %s:%s... ", host, port);
	fd = connect_to(host, port);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	conn = NULL;
	if (secure) {
		if (!insecure && !roots.n && x509_store_load(&roots, TLS_CA_FILE) <= 0)
			fail(5, TLS_CA_FILE, "cannot load trusted certificates");
		conn = tls_connect(fd, host, &roots, insecure ? TLS_INSECURE : 0, err, sizeof err);
		if (!conn)
			fail(5, host, err);
	}
	if (!quiet)
		dprintf(2, conn ? "connected (%s).\n" : "connected.\n", conn ? tls_cipher(conn) : "");
	return fd;
}

static void close_connection(int fd)
{
	tls_close(conn);
	conn = NULL;
	close(fd);
}

static void send_request(int fd, const char *host, const char *port, const char *path, int secure)
{
	int usual = !strcmp(port, secure ? "443" : "80");
	char request[4096];
	size_t n = snprintf(request, sizeof request,
			    "GET /%s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: wget-bishop\r\nAccept: */*\r\nConnection: close\r\n\r\n",
			    path, host, usual ? "" : ":", usual ? "" : port);
	if (n >= sizeof request)
		fail(1, "URL too long", NULL);
	if ((conn ? tls_write(conn, request, n) : write(fd, request, n)) != (ssize_t)n)
		fail(4, "write", conn ? tls_error(conn) : strerror(errno));
}

static void read_reply(int fd, const char *host, struct reply *r)
{
	char line[8192], *v;
	memset(r, 0, sizeof *r);
	r->length = -1;
	blen = bpos = 0;
	if (get_line(fd, line, sizeof line) < 12 || strncmp(line, "HTTP/1.", 7) || line[8] != ' ')
		fail(4, host, "invalid response");
	r->status = atoi(line + 9);
	for (v = line + 9; *v; v++)
		if ((unsigned char)*v < 32 || *v == 127)
			*v = '?';
	if (!quiet)
		dprintf(2, "HTTP request sent, awaiting response... %s\n", line + 9);
	while (get_line(fd, line, sizeof line) > 0) {
		v = strchr(line, ':');
		if (!v)
			continue;
		*v++ = 0;
		v += strspn(v, " \t");
		if (!strcasecmp(line, "Content-Length"))
			r->length = strtoll(v, NULL, 10);
		else if (!strcasecmp(line, "Transfer-Encoding") && strstr(v, "chunked"))
			r->chunked = 1;
		else if (!strcasecmp(line, "Location") && strlen(v) < sizeof r->location)
			strcpy(r->location, v);
	}
}

static void follow(char *url, size_t size, const char *to, const char *host, const char *port, const char *path, int secure)
{
	static const char scheme_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.";
	const char *scheme = secure ? "https" : "http";
	size_t n = strspn(to, scheme_chars);
	char next[4200];
	int dir = strcspn(path, "?");
	while (dir > 0 && path[dir - 1] != '/')
		dir--;
	if (n && !strncmp(to + n, "://", 3))
		snprintf(next, sizeof next, "%s", to);
	else if (to[0] == '/' && to[1] == '/')
		snprintf(next, sizeof next, "%s:%s", scheme, to);
	else if (to[0] == '/')
		snprintf(next, sizeof next, "%s://%s:%s%s", scheme, host, port, to);
	else
		snprintf(next, sizeof next, "%s://%s:%s/%.*s%s", scheme, host, port, dir, path, to);
	if (strlen(next) >= size - 1)
		fail(4, "redirect URL too long", NULL);
	if (secure && strncasecmp(next, "https://", 8))
		fail(4, next, "refusing to follow a redirect from HTTPS to an unencrypted URL");
	strcpy(url, next);
	if (!quiet)
		dprintf(2, "Location: %s [following]\n", url);
}

static unsigned long long copy_chunks(int fd, int out)
{
	unsigned long long total = 0, n;
	char line[8192], *end;
	for (;;) {
		if (get_line(fd, line, sizeof line) < 0)
			fail(4, "connection closed early", NULL);
		n = strtoull(line, &end, 16);
		if (end == line)
			fail(4, "invalid chunk", NULL);
		if (!n)
			return total;
		total += copy(fd, out, n, 1);
		get_line(fd, line, sizeof line);
	}
}

static void save(int fd, const struct reply *r, const char *name)
{
	int out = strcmp(name, "-") ? open(name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : 1;
	unsigned long long total;
	if (out < 0)
		fail(3, name, strerror(errno));
	if (!quiet)
		dprintf(2, "Saving to: '%s'\n", name);
	total = r->chunked ? copy_chunks(fd, out) : copy(fd, out, r->length, r->length >= 0);
	close_connection(fd);
	if (out != 1 && close(out) < 0)
		fail(3, name, strerror(errno));
	if (!quiet)
		dprintf(2, "'%s' saved [%llu]\n", name, total);
}

int main(int argc, char **argv)
{
	const char *out_name = NULL, *first;
	char url[2048], error[64], *host, *port, *path;
	struct reply r;
	int fd, secure, redirects = 0;
	(void)argc;
	first = read_options(argv, &out_name);
	if (strlen(first) >= sizeof url - 1)
		fail(1, "URL too long", NULL);
	strcpy(url, first);
	for (;;) {
		split(url, &host, &port, &path, &secure);
		fd = open_connection(host, port, secure);
		send_request(fd, host, port, path, secure);
		read_reply(fd, host, &r);
		if (r.status < 300 || r.status >= 400 || !*r.location)
			break;
		close_connection(fd);
		if (++redirects > 10)
			fail(4, "too many redirects", NULL);
		follow(url, sizeof url, r.location, host, port, path, secure);
	}
	if (r.status != 200) {
		snprintf(error, sizeof error, "server returned status %d", r.status);
		fail(8, first, error);
	}
	if (!out_name) {
		out_name = default_name(path);
		if (!strcmp(out_name, "-"))
			out_name = "./-";
	}
	save(fd, &r, out_name);
	return 0;
}
