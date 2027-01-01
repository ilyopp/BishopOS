#ifndef _POLL_H
#define _POLL_H

struct pollfd {
	int fd;
	short events, revents;
};

typedef unsigned long nfds_t;

#define POLLIN 0x1
#define POLLPRI 0x2
#define POLLOUT 0x4
#define POLLERR 0x8
#define POLLHUP 0x10
#define POLLNVAL 0x20

int poll(struct pollfd *, nfds_t, int);

#endif
