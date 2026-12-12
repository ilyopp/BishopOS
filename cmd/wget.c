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

int main(int argc, char **argv)
{
	const char *out_name = NULL, *url_arg = NULL;
	char url[2048], line[8192];
	int i, redirects = 0;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-q") || !strcmp(argv[i], "--quiet"))
			quiet = 1;
		else if (!strcmp(argv[i], "-O") && i + 1 < argc)
			out_name = argv[++i];
		else if (!strncmp(argv[i], "-O", 2) && argv[i][2])
			out_name = argv[i] + 2;
		else if (!strncmp(argv[i], "--output-document=", 18))
			out_name = argv[i] + 18;
		else if (!strcmp(argv[i], "--no-check-certificate"))
			insecure = 1;
		else if (!strcmp(argv[i], "-T") && i + 1 < argc)
			timeout_ms = atoi(argv[++i]) * 1000;
		else if (!strncmp(argv[i], "--max-size=", 11)) {
			char *end;
			max_size = strtoull(argv[i] + 11, &end, 10);
			if (!max_size || *end)
				fail(2, "--max-size needs a positive number of bytes", NULL);
		}
		else if (argv[i][0] == '-' && argv[i][1])
			fail(2, "usage: wget [-q] [-O FILE] [-T SECONDS] [--max-size=BYTES] [--no-check-certificate] URL", NULL);
		else if (url_arg)
			fail(2, "only one URL is supported", NULL);
		else
			url_arg = argv[i];
	}
	if (!url_arg)
		fail(2, "usage: wget [-q] [-O FILE] [-T SECONDS] URL", NULL);
	if (timeout_ms <= 0)
		timeout_ms = 30000;
	if (strlen(url_arg) >= sizeof url - 1)
		fail(1, "URL too long", NULL);
	strcpy(url, url_arg);
	for (;;) {
		char *host, *port, *path, location[2048];
		int have_location = 0;
		int fd, status, chunked = 0, out, secure;
		const char *scheme_name, *default_port;
		char request[4096];
		size_t rlen;
		long long length = -1;
		unsigned long long total = 0;
		split(url, &host, &port, &path, &secure);
		scheme_name = secure ? "https" : "http";
		default_port = secure ? "443" : "80";
		if (!quiet)
			dprintf(2, "Connecting to %s:%s... ", host, port);
		fd = connect_to(host, port);
		{
			struct timeval tv = { timeout_ms / 1000, timeout_ms % 1000 * 1000 };
			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
			setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
		}
		conn = NULL;
		if (secure) {
			char err[200];
			if (!insecure && !roots.n && x509_store_load(&roots, TLS_CA_FILE) <= 0)
				fail(5, TLS_CA_FILE, "cannot load trusted certificates");
			conn = tls_connect(fd, host, &roots, insecure ? TLS_INSECURE : 0, err, sizeof err);
			if (!conn)
				fail(5, host, err);
		}
		if (!quiet)
			dprintf(2, conn ? "connected (%s).\n" : "connected.\n", conn ? tls_cipher(conn) : "");
		rlen = snprintf(request, sizeof request,
				"GET /%s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: wget-bishop\r\nAccept: */*\r\nConnection: close\r\n\r\n",
				path, host, strcmp(port, default_port) ? ":" : "", strcmp(port, default_port) ? port : "");
		if (rlen >= sizeof request)
			fail(1, "URL too long", NULL);
		if ((conn ? tls_write(conn, request, rlen) : write(fd, request, rlen)) != (ssize_t)rlen)
			fail(4, "write", conn ? tls_error(conn) : strerror(errno));
		blen = bpos = 0;
		if (get_line(fd, line, sizeof line) < 12 || strncmp(line, "HTTP/1.", 7) || line[8] != ' ')
			fail(4, host, "invalid response");
		status = atoi(line + 9);
		for (i = 9; line[i]; i++)
			if ((unsigned char)line[i] < 32 || line[i] == 127)
				line[i] = '?';
		if (!quiet)
			dprintf(2, "HTTP request sent, awaiting response... %s\n", line + 9);
		while (get_line(fd, line, sizeof line) > 0) {
			char *v = strchr(line, ':');
			if (!v)
				continue;
			*v++ = 0;
			v += strspn(v, " \t");
			if (!strcasecmp(line, "Content-Length"))
				length = strtoll(v, NULL, 10);
			else if (!strcasecmp(line, "Transfer-Encoding") && strstr(v, "chunked"))
				chunked = 1;
			else if (!strcasecmp(line, "Location") && strlen(v) < sizeof location) {
				strcpy(location, v);
				have_location = 1;
			}
		}
		if (status >= 300 && status < 400 && have_location) {
			char next[4200];
			size_t scheme = strspn(location, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
			tls_close(conn);
			conn = NULL;
			close(fd);
			if (++redirects > 10)
				fail(4, "too many redirects", NULL);
			if (scheme && !strncmp(location + scheme, "://", 3))
				snprintf(next, sizeof next, "%s", location);
			else if (location[0] == '/' && location[1] == '/')
				snprintf(next, sizeof next, "%s:%s", scheme_name, location);
			else if (location[0] == '/')
				snprintf(next, sizeof next, "%s://%s:%s%s", scheme_name, host, port, location);
			else {
				int dir = strcspn(path, "?");
				while (dir > 0 && path[dir - 1] != '/')
					dir--;
				snprintf(next, sizeof next, "%s://%s:%s/%.*s%s", scheme_name, host, port, dir, path, location);
			}
			if (strlen(next) >= sizeof url - 1)
				fail(4, "redirect URL too long", NULL);
			if (secure && strncasecmp(next, "https://", 8))
				fail(4, next, "refusing to follow a redirect from HTTPS to an unencrypted URL");
			strcpy(url, next);
			if (!quiet)
				dprintf(2, "Location: %s [following]\n", url);
			continue;
		}
		if (status != 200) {
			snprintf(line, sizeof line, "server returned status %d", status);
			fail(8, url_arg, line);
		}
		if (!out_name) {
			out_name = default_name(path);
			if (!strcmp(out_name, "-"))
				out_name = "./-";
		}
		out = strcmp(out_name, "-") ? open(out_name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : 1;
		if (out < 0)
			fail(3, out_name, strerror(errno));
		if (!quiet)
			dprintf(2, "Saving to: '%s'\n", out_name);
		if (chunked) {
			for (;;) {
				char *end;
				unsigned long long n;
				if (get_line(fd, line, sizeof line) < 0)
					fail(4, "connection closed early", NULL);
				n = strtoull(line, &end, 16);
				if (end == line)
					fail(4, "invalid chunk", NULL);
				if (!n)
					break;
				total += copy(fd, out, n, 1);
				get_line(fd, line, sizeof line);
			}
		} else {
			total = copy(fd, out, length, length >= 0);
		}
		tls_close(conn);
		conn = NULL;
		close(fd);
		if (out != 1 && close(out) < 0)
			fail(3, out_name, strerror(errno));
		if (!quiet)
			dprintf(2, "'%s' saved [%llu]\n", out_name, total);
		return 0;
	}
}
