#ifndef LOGIND_H
#define LOGIND_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define LOGIND "/usr/lib/elogind/elogind"
#define LOGIND_ENABLED "/etc/svc/enabled"
#define LOGIND_BUS "/run/dbus/system_bus_socket"
#define LOGIND_WAIT 8

struct logind_buf {
	unsigned char b[2048];
	size_t n;
	int bad;
};

static void logind_pad(struct logind_buf *m, size_t to)
{
	while (m->n % to && m->n < sizeof m->b)
		m->b[m->n++] = 0;
}

static void logind_raw(struct logind_buf *m, const void *p, size_t n)
{
	if (n > sizeof m->b - m->n) {
		m->bad = 1;
		return;
	}
	memcpy(m->b + m->n, p, n);
	m->n += n;
}

static void logind_u32(struct logind_buf *m, uint32_t v)
{
	logind_pad(m, 4);
	logind_raw(m, &v, 4);
}

static void logind_str(struct logind_buf *m, const char *s)
{
	logind_u32(m, strlen(s));
	logind_raw(m, s, strlen(s) + 1);
}

static void logind_field(struct logind_buf *m, int code, char type, const char *s)
{
	unsigned char head[4] = { code, 1, type, 0 };
	logind_pad(m, 8);
	logind_raw(m, head, 4);
	if (type == 'g') {
		unsigned char len = strlen(s);
		logind_raw(m, &len, 1);
		logind_raw(m, s, len + 1);
	} else
		logind_str(m, s);
}

static int logind_wait(int fd, int events, time_t end)
{
	struct pollfd p = { fd, events, 0 };
	for (;;) {
		time_t left = end - time(NULL);
		int r;
		if (left <= 0) {
			errno = ETIMEDOUT;
			return -1;
		}
		r = poll(&p, 1, left * 1000);
		if (r > 0)
			return 0;
		if (r < 0 && errno != EINTR)
			return -1;
	}
}

static int logind_write(int fd, const void *p, size_t n, time_t end)
{
	const char *s = p;
	while (n) {
		ssize_t w;
		if (logind_wait(fd, POLLOUT, end) < 0)
			return -1;
		w = send(fd, s, n, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (w < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (w <= 0)
			return -1;
		s += w;
		n -= w;
	}
	return 0;
}

static int logind_read(int fd, void *p, size_t n, int *got, time_t end)
{
	char *s = p;
	while (n) {
		union {
			struct cmsghdr h;
			char b[128];
		} c;
		struct iovec v = { s, n };
		struct msghdr h;
		struct cmsghdr *m;
		ssize_t r;
		if (logind_wait(fd, POLLIN, end) < 0)
			return -1;
		memset(&h, 0, sizeof h);
		h.msg_iov = &v;
		h.msg_iovlen = 1;
		h.msg_control = c.b;
		h.msg_controllen = sizeof c.b;
		r = recvmsg(fd, &h, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
		if (r < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (r <= 0)
			return -1;
		for (m = CMSG_FIRSTHDR(&h); m; m = CMSG_NXTHDR(&h, m)) {
			size_t i, count = m->cmsg_len > sizeof *m ? (m->cmsg_len - sizeof *m) / sizeof(int) : 0;
			if (m->cmsg_level != SOL_SOCKET || m->cmsg_type != SCM_RIGHTS)
				continue;
			for (i = 0; i < count; i++) {
				int f;
				memcpy(&f, CMSG_DATA(m) + i * sizeof f, sizeof f);
				if (*got < 0)
					*got = f;
				else
					close(f);
			}
		}
		s += r;
		n -= r;
	}
	return 0;
}

static const char *logind_next(const struct logind_buf *m, size_t *at)
{
	uint32_t len;
	const char *s;
	*at = (*at + 3) & ~(size_t)3;
	if (*at + 4 > m->n)
		return NULL;
	memcpy(&len, m->b + *at, 4);
	if (len >= m->n - *at - 4 || m->b[*at + 4 + len])
		return NULL;
	s = (const char *)m->b + *at + 4;
	*at += 4 + len + 1;
	return s;
}

static int logind_call(int fd, uint32_t serial, const char *dest, const char *path, const char *iface, const char *member,
		       const char *sig, const struct logind_buf *body, struct logind_buf *reply, int *got, time_t end)
{
	struct logind_buf m = { .n = 0 };
	unsigned char head[4] = { 'l', 1, 0, 1 };
	uint32_t len;
	logind_raw(&m, head, 4);
	logind_u32(&m, body ? body->n : 0);
	logind_u32(&m, serial);
	logind_u32(&m, 0);
	logind_field(&m, 1, 'o', path);
	logind_field(&m, 2, 's', iface);
	logind_field(&m, 3, 's', member);
	logind_field(&m, 6, 's', dest);
	if (body)
		logind_field(&m, 8, 'g', sig);
	len = m.n - 16;
	memcpy(m.b + 12, &len, 4);
	logind_pad(&m, 8);
	if (body)
		logind_raw(&m, body->b, body->n);
	if (m.bad || (body && body->bad) || logind_write(fd, m.b, m.n, end) < 0)
		return -1;
	for (;;) {
		unsigned char fixed[16];
		uint32_t size, fields, to = 0;
		size_t at, all;
		struct logind_buf in;
		if (logind_read(fd, fixed, sizeof fixed, got, end) < 0)
			return -1;
		memcpy(&size, fixed + 4, 4);
		memcpy(&fields, fixed + 12, 4);
		if (fixed[0] != 'l' || fields > sizeof in.b || size > sizeof in.b)
			return -1;
		all = ((fields + 7) & ~7u) + size;
		if (all > sizeof in.b || logind_read(fd, in.b, all, got, end) < 0)
			return -1;
		for (at = 0; at + 8 <= fields;) {
			uint32_t l;
			if (in.b[at] == 5 && in.b[at + 2] == 'u')
				memcpy(&to, in.b + at + 4, 4);
			if (in.b[at + 2] == 'g')
				at += 4 + 1 + in.b[at + 4] + 1;
			else if (in.b[at + 2] == 'u')
				at += 8;
			else {
				memcpy(&l, in.b + at + 4, 4);
				if (l > fields)
					return -1;
				at += 8 + l + 1;
			}
			at = (at + 7) & ~(size_t)7;
		}
		if (to != serial || (fixed[1] != 2 && fixed[1] != 3))
			continue;
		reply->n = size;
		memcpy(reply->b, in.b + all - size, size);
		if (fixed[1] == 3) {
			const char *why = logind_next(reply, &(size_t){ 0 });
			fprintf(stderr, "login: elogind: %s\n", why ? why : "refused");
			return -1;
		}
		return 0;
	}
}

static int logind_wanted(void)
{
	char line[128];
	FILE *f = access(LOGIND, X_OK) == 0 ? fopen(LOGIND_ENABLED, "re") : NULL;
	int found = 0;
	while (f && !found && fgets(line, sizeof line, f)) {
		line[strcspn(line, " \t\n#")] = 0;
		found = !strcmp(line, "elogind");
	}
	if (f)
		fclose(f);
	return found;
}

static int logind_connect(time_t end)
{
	struct sockaddr_un to = { .sun_family = AF_UNIX, .sun_path = LOGIND_BUS };
	struct timespec nap = { 0, 50000000 };
	for (;;) {
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0)
			return -1;
		if (connect(fd, (struct sockaddr *)&to, sizeof to) == 0)
			return fd;
		close(fd);
		if (time(NULL) >= end)
			return -1;
		nanosleep(&nap, NULL);
	}
}

static int logind_auth(int fd, time_t end)
{
	static const char *const say[] = { "AUTH EXTERNAL 30\r\n", "NEGOTIATE_UNIX_FD\r\n" };
	static const char *const want[] = { "OK ", "AGREE_UNIX_FD" };
	int i, none = -1;
	if (logind_write(fd, "", 1, end) < 0)
		return -1;
	for (i = 0; i < 2; i++) {
		char line[256];
		size_t n = 0;
		if (logind_write(fd, say[i], strlen(say[i]), end) < 0)
			return -1;
		do {
			if (n + 1 >= sizeof line || logind_read(fd, line + n, 1, &none, end) < 0)
				return -1;
		} while (line[n++] != '\n');
		if (strncmp(line, want[i], strlen(want[i])))
			return -1;
	}
	return logind_write(fd, "BEGIN\r\n", 7, end);
}

static int logind_open(unsigned uid, const char *type, const char *desktop, const char *tty, unsigned vt, char *id, size_t size)
{
	struct logind_buf body = { .n = 0 }, reply;
	time_t end = time(NULL) + LOGIND_WAIT;
	int fd, held = -1, ok = 0;
	size_t at = 0;
	const char *s;
	if (!logind_wanted() || (fd = logind_connect(end)) < 0)
		return -1;
	logind_u32(&body, uid);
	logind_u32(&body, getpid());
	logind_str(&body, "login");
	logind_str(&body, type);
	logind_str(&body, "user");
	logind_str(&body, desktop);
	logind_str(&body, vt ? "seat0" : "");
	logind_u32(&body, vt);
	logind_str(&body, tty);
	logind_str(&body, "");
	logind_u32(&body, 0);
	logind_str(&body, "");
	logind_str(&body, "");
	logind_u32(&body, 0);
	logind_pad(&body, 8);
	if (logind_auth(fd, end) == 0 &&
	    logind_call(fd, 1, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", "", NULL, &reply, &held, end) == 0 &&
	    logind_call(fd, 2, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "CreateSession",
			"uusssssussbssa(sv)", &body, &reply, &held, end) == 0 &&
	    held >= 0 && (s = logind_next(&reply, &at)) && *s && strlen(s) < size) {
		strcpy(id, s);
		ok = 1;
	}
	close(fd);
	if (!ok && held >= 0)
		close(held);
	return ok ? held : -1;
}

#endif
