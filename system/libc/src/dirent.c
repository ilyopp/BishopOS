#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include "syscall.h"

#define DIR_MAX 64

struct __dir {
	char buf[4096] __attribute__((aligned(8)));
	int fd;
	int pos;
	int len;
};

static struct __dir pool[DIR_MAX];
static char used[DIR_MAX];

DIR *fdopendir(int fd)
{
	int i;
	for (i = 0; i < DIR_MAX && used[i]; i++)
		;
	if (i == DIR_MAX) {
		errno = EMFILE;
		return NULL;
	}
	used[i] = 1;
	pool[i].fd = fd;
	pool[i].pos = pool[i].len = 0;
	return &pool[i];
}

DIR *opendir(const char *path)
{
	int i, fd;
	DIR *d;
	for (i = 0; i < DIR_MAX && used[i]; i++)
		;
	if (i == DIR_MAX) {
		errno = EMFILE;
		return NULL;
	}
	fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	if ((d = fdopendir(fd)))
		return d;
	close(fd);
	return NULL;
}


struct dirent *readdir(DIR *d)
{
	struct dirent *e;
	if (d->pos >= d->len) {
		long n = syscall3(SYS_getdents64, d->fd, d->buf, sizeof d->buf);
		if (n <= 0)
			return NULL;
		d->len = n;
		d->pos = 0;
	}
	e = (struct dirent *)(d->buf + d->pos);
	d->pos += e->d_reclen;
	return e;
}

int closedir(DIR *d)
{
	int r = close(d->fd);
	used[d - pool] = 0;
	return r;
}
