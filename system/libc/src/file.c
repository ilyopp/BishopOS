#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define F_EOF   1
#define F_ERR   2
#define F_READ  4
#define F_WRITE 8
#define F_ALLOC 16
#define F_INIT  32

struct __file {
	int fd;
	int mode;
	int flags;
	int unget;
	char *buf;
	size_t cap, pos, len;
	struct __file *next;
};

static char in_buf[BUFSIZ], out_buf[BUFSIZ];
static struct __file f_in = { 0, _IOFBF, 0, EOF, in_buf, BUFSIZ, 0, 0, NULL };
static struct __file f_out = { 1, _IOFBF, 0, EOF, out_buf, BUFSIZ, 0, 0, NULL };
static struct __file f_err = { 2, _IONBF, F_INIT, EOF, NULL, 0, 0, 0, NULL };
FILE *const stdin = &f_in, *const stdout = &f_out, *const stderr = &f_err;
static struct __file *opened;

static int write_out(FILE *f)
{
	size_t off = 0;
	ssize_t w;
	while (off < f->len) {
		w = write(f->fd, f->buf + off, f->len - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			f->flags |= F_ERR;
			f->len = 0;
			return EOF;
		}
		off += w;
	}
	f->len = 0;
	return 0;
}

static int flush_one(FILE *f)
{
	if (f->flags & F_WRITE) {
		f->flags &= ~F_WRITE;
		return write_out(f);
	}
	if (f->flags & F_READ) {
		if (f->len > f->pos)
			lseek(f->fd, -(off_t)(f->len - f->pos), SEEK_CUR);
		f->pos = f->len = 0;
		f->unget = EOF;
		f->flags &= ~F_READ;
	}
	return 0;
}

int fflush(FILE *f)
{
	int r = 0;
	if (f)
		return flush_one(f);
	if (f_out.flags & F_WRITE)
		r |= flush_one(&f_out);
	for (f = opened; f; f = f->next)
		if (f->flags & F_WRITE)
			r |= flush_one(f);
	return r;
}

static void init(FILE *f)
{
	if (f->flags & F_INIT)
		return;
	f->flags |= F_INIT;
	if (f == &f_out && isatty(1))
		f->mode = _IOLBF;
}

int setvbuf(FILE *f, char *buf, int mode, size_t size)
{
	(void)buf;
	(void)size;
	fflush(f);
	f->mode = mode;
	f->flags |= F_INIT;
	return 0;
}

FILE *fdopen(int fd, const char *mode)
{
	FILE *f = calloc(1, sizeof *f);
	(void)mode;
	if (!f)
		return NULL;
	f->buf = malloc(BUFSIZ);
	if (!f->buf) {
		free(f);
		return NULL;
	}
	f->fd = fd;
	f->cap = BUFSIZ;
	f->unget = EOF;
	f->mode = isatty(fd) ? _IOLBF : _IOFBF;
	f->flags = F_ALLOC | F_INIT;
	f->next = opened;
	opened = f;
	return f;
}

FILE *fopen(const char *path, const char *mode)
{
	int flags, fd;
	FILE *f;
	switch (*mode) {
	case 'r': flags = 0; break;
	case 'w': flags = O_CREAT | O_TRUNC; break;
	case 'a': flags = O_CREAT | O_APPEND; break;
	default:
		errno = EINVAL;
		return NULL;
	}
	if (strchr(mode, '+'))
		flags |= O_RDWR;
	else if (*mode != 'r')
		flags |= O_WRONLY;
	fd = open(path, flags | O_CLOEXEC, 0666);
	if (fd < 0)
		return NULL;
	if (*mode == 'a')
		lseek(fd, 0, SEEK_END);
	f = fdopen(fd, mode);
	if (!f)
		close(fd);
	return f;
}

int fclose(FILE *f)
{
	FILE **p;
	int r;
	if (!f)
		return EOF;
	r = flush_one(f);
	if (close(f->fd) < 0)
		r = EOF;
	if (f->flags & F_ALLOC) {
		for (p = &opened; *p; p = &(*p)->next)
			if (*p == f) {
				*p = f->next;
				break;
			}
		free(f->buf);
		free(f);
	}
	return r;
}

int __fbuffered(FILE *f)
{
	init(f);
	return f->buf && f->mode != _IONBF;
}

int fileno(FILE *f)
{
	return f->fd;
}

int feof(FILE *f)
{
	return f->flags & F_EOF;
}

int ferror(FILE *f)
{
	return f->flags & F_ERR;
}

void clearerr(FILE *f)
{
	f->flags &= ~(F_EOF | F_ERR);
}

static int fill(FILE *f)
{
	ssize_t n;
	if (f->flags & F_WRITE)
		flush_one(f);
	if (f == &f_in && (f_out.flags & F_WRITE))
		flush_one(&f_out);
	f->flags |= F_READ;
	do
		n = read(f->fd, f->buf, f->cap);
	while (n < 0 && errno == EINTR);
	f->pos = 0;
	f->len = n > 0 ? n : 0;
	if (n == 0)
		f->flags |= F_EOF;
	if (n < 0)
		f->flags |= F_ERR;
	return n > 0;
}

int fgetc(FILE *f)
{
	int c;
	if (f->unget != EOF) {
		c = f->unget;
		f->unget = EOF;
		return c;
	}
	if (f->flags & F_EOF)
		return EOF;
	if (!f->buf) {
		unsigned char ch;
		ssize_t n = read(f->fd, &ch, 1);
		if (n == 1)
			return ch;
		f->flags |= n < 0 ? F_ERR : F_EOF;
		return EOF;
	}
	if (f->pos >= f->len && !fill(f))
		return EOF;
	return (unsigned char)f->buf[f->pos++];
}

int getc(FILE *f)
{
	return fgetc(f);
}

int getchar(void)
{
	return fgetc(stdin);
}

int ungetc(int c, FILE *f)
{
	if (c == EOF)
		return EOF;
	f->unget = (unsigned char)c;
	f->flags &= ~F_EOF;
	return c;
}

ssize_t getdelim(char **line, size_t *size, int delim, FILE *f)
{
	size_t n = 0;
	char *p;
	int c;
	for (;;) {
		c = fgetc(f);
		if (c == EOF)
			break;
		if (n + 2 > *size || !*line) {
			size_t cap = *size < 64 ? 128 : *size * 2;
			p = realloc(*line, cap);
			if (!p) {
				f->flags |= F_ERR;
				return -1;
			}
			*line = p;
			*size = cap;
		}
		(*line)[n++] = c;
		if (c == delim)
			break;
	}
	if (!n)
		return -1;
	(*line)[n] = 0;
	return n;
}

ssize_t getline(char **line, size_t *size, FILE *f)
{
	return getdelim(line, size, '\n', f);
}

char *fgets(char *s, int size, FILE *f)
{
	int n = 0, c;
	while (n + 1 < size) {
		c = fgetc(f);
		if (c == EOF)
			break;
		s[n++] = c;
		if (c == '\n')
			break;
	}
	if (size == 1) {
		*s = 0;
		return s;
	}
	if (!n || size < 1)
		return NULL;
	s[n] = 0;
	return s;
}

size_t fread(void *buf, size_t size, size_t count, FILE *f)
{
	size_t total = size * count, n = 0;
	int c;
	char *p = buf;
	while (n < total && (c = fgetc(f)) != EOF)
		p[n++] = c;
	return size ? n / size : 0;
}

int fputc(int c, FILE *f)
{
	unsigned char ch = c;
	init(f);
	if (f->mode == _IONBF || !f->buf) {
		if (write(f->fd, &ch, 1) != 1) {
			f->flags |= F_ERR;
			return EOF;
		}
		return ch;
	}
	if (f->flags & F_READ)
		flush_one(f);
	f->flags |= F_WRITE;
	f->buf[f->len++] = ch;
	if (f->len == f->cap || (f->mode == _IOLBF && ch == '\n'))
		if (write_out(f))
			return EOF;
	return ch;
}

int putc(int c, FILE *f)
{
	return fputc(c, f);
}

int putchar(int c)
{
	return fputc(c, stdout);
}

size_t fwrite(const void *buf, size_t size, size_t count, FILE *f)
{
	const unsigned char *p = buf;
	size_t total = size * count, i;
	init(f);
	if (f->mode == _IONBF || !f->buf || (f->mode == _IOFBF && total >= f->cap)) {
		if (fflush(f))
			return 0;
		for (i = 0; i < total;) {
			ssize_t w = write(f->fd, p + i, total - i);
			if (w < 0 && errno == EINTR)
				continue;
			if (w <= 0) {
				f->flags |= F_ERR;
				return size ? i / size : 0;
			}
			i += w;
		}
		return count;
	}
	for (i = 0; i < total; i++)
		if (fputc(p[i], f) == EOF)
			return size ? i / size : 0;
	return count;
}

int fputs(const char *s, FILE *f)
{
	size_t n = strlen(s);
	return fwrite(s, 1, n, f) == n ? 0 : EOF;
}

int puts(const char *s)
{
	if (fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF)
		return EOF;
	return 0;
}

int fseek(FILE *f, long off, int whence)
{
	int ug = f->unget != EOF;
	if (flush_one(f))
		return -1;
	if (whence == SEEK_CUR)
		off -= ug;
	if (lseek(f->fd, off, whence) < 0)
		return -1;
	f->pos = f->len = 0;
	f->unget = EOF;
	f->flags &= ~(F_EOF | F_READ);
	return 0;
}

long ftell(FILE *f)
{
	off_t cur;
	if ((f->flags & F_WRITE) && flush_one(f))
		return -1;
	cur = lseek(f->fd, 0, SEEK_CUR);
	if (cur < 0)
		return -1;
	if (f->flags & F_READ)
		cur -= (off_t)(f->len - f->pos);
	return cur - (f->unget != EOF);
}

void rewind(FILE *f)
{
	fseek(f, 0, SEEK_SET);
	f->flags &= ~F_ERR;
}

FILE *freopen(const char *path, const char *mode, FILE *f)
{
	FILE *n;
	flush_one(f);
	if (!path) {
		errno = EINVAL;
		return NULL;
	}
	n = fopen(path, mode);
	if (!n)
		return NULL;
	if (n->fd != f->fd) {
		if (dup2(n->fd, f->fd) < 0) {
			fclose(n);
			return NULL;
		}
		if (*mode == 'a')
			lseek(f->fd, 0, SEEK_END);
		fclose(n);
	} else {
		n->fd = -1;
		fclose(n);
	}
	f->pos = f->len = 0;
	f->unget = EOF;
	f->flags &= ~(F_EOF | F_ERR | F_READ | F_WRITE | F_INIT);
	if (f->buf)
		f->mode = _IOFBF;
	return f;
}

int remove(const char *path)
{
	if (unlink(path) == 0)
		return 0;
	if (errno == EISDIR || errno == EPERM)
		return rmdir(path);
	return -1;
}
