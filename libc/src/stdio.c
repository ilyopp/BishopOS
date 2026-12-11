#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct out {
	FILE *f;
	int fd;
	char *s;
	size_t cap;
	size_t n;
	size_t t;
	char tmp[256];
};

static void flush(struct out *o)
{
	size_t off = 0;
	while (off < o->t) {
		ssize_t w = write(o->fd, o->tmp + off, o->t - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		off += w;
	}
	o->t = 0;
}

static void emit(struct out *o, char c)
{
	if (o->f) {
		fputc(c, o->f);
	} else if (o->fd >= 0) {
		if (o->t == sizeof o->tmp)
			flush(o);
		o->tmp[o->t++] = c;
	} else if (o->n + 1 < o->cap) {
		o->s[o->n] = c;
	}
	o->n++;
}

static void pad(struct out *o, int n, char c)
{
	while (n-- > 0)
		emit(o, c);
}

static size_t utoa(char *end, unsigned long u, int base)
{
	char *p = end;
	do {
		*--p = "0123456789abcdef"[u % base];
		u /= base;
	} while (u);
	return end - p;
}

static size_t ftoa(char *buf, double v, int prec)
{
	unsigned long ip, fr, scale = 1;
	size_t n = 0, len;
	char tmp[24];
	int i;
	if (v != v)
		return (size_t)(memcpy(buf, "nan", 3), 3);
	if (v > 1.8e19)
		return (size_t)(memcpy(buf, "inf", 3), 3);
	if (prec > 17)
		prec = 17;
	for (i = 0; i < prec; i++)
		scale *= 10;
	ip = (unsigned long)v;
	fr = (unsigned long)((v - (double)ip) * scale + 0.5);
	if (fr >= scale) {
		ip++;
		fr -= scale;
	}
	len = utoa(tmp + sizeof tmp, ip, 10);
	memcpy(buf, tmp + sizeof tmp - len, len);
	n = len;
	if (prec) {
		buf[n++] = '.';
		for (i = prec - 1; i >= 0; i--) {
			buf[n + i] = '0' + fr % 10;
			fr /= 10;
		}
		n += prec;
	}
	return n;
}

static void format(struct out *o, const char *f, va_list ap)
{
	char num[48];
	const char *s;
	unsigned long u;
	size_t len, i;
	int left, zero, width, lng, neg, base, fill, prec;

	for (; *f; f++) {
		if (*f != '%') {
			emit(o, *f);
			continue;
		}
		left = zero = width = lng = neg = 0;
		prec = -1;
		base = 10;
		for (f++; *f == '-' || *f == '0'; f++) {
			if (*f == '-')
				left = 1;
			else
				zero = 1;
		}
		if (*f == '*') {
			width = va_arg(ap, int);
			if (width < 0) {
				left = 1;
				width = -width;
			}
			f++;
		}
		for (; *f >= '0' && *f <= '9'; f++)
			width = width * 10 + *f - '0';
		if (*f == '.') {
			prec = 0;
			if (*++f == '*') {
				prec = va_arg(ap, int);
				f++;
			}
			for (; *f >= '0' && *f <= '9'; f++)
				prec = prec * 10 + *f - '0';
		}
		for (; *f == 'l' || *f == 'z'; f++)
			lng = 1;
		switch (*f) {
		case '\0':
			return;
		case 'c':
			num[0] = (char)va_arg(ap, int);
			s = num;
			len = 1;
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			for (len = 0; s[len] && (prec < 0 || len < (size_t)prec); len++)
				;
			break;
		case 'd':
		case 'i': {
			long v = lng ? va_arg(ap, long) : va_arg(ap, int);
			neg = v < 0;
			u = neg ? -(unsigned long)v : (unsigned long)v;
			goto number;
		}
		case 'f':
		case 'F': {
			double v = va_arg(ap, double);
			neg = v < 0;
			len = ftoa(num, neg ? -v : v, prec < 0 ? 6 : prec);
			s = num;
			break;
		}
		case 'p':
			emit(o, '0');
			emit(o, 'x');
			u = (unsigned long)va_arg(ap, void *);
			base = 16;
			goto number;
		case 'x':
			base = 16;
			goto unsigned_arg;
		case 'o':
			base = 8;
			goto unsigned_arg;
		case 'u':
		unsigned_arg:
			u = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
		number:
			len = utoa(num + sizeof num, u, base);
			s = num + sizeof num - len;
			break;
		default:
			emit(o, *f);
			continue;
		}
		fill = width - (int)len - neg;
		if (!left && !zero)
			pad(o, fill, ' ');
		if (neg)
			emit(o, '-');
		if (!left && zero)
			pad(o, fill, '0');
		for (i = 0; i < len; i++)
			emit(o, s[i]);
		if (left)
			pad(o, fill, ' ');
	}
}

int vdprintf(int fd, const char *fmt, va_list ap)
{
	struct out o = { .fd = fd };
	format(&o, fmt, ap);
	flush(&o);
	return o.n;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
	struct out o = { .fd = -1, .s = buf, .cap = size };
	format(&o, fmt, ap);
	if (size)
		buf[o.n < size ? o.n : size - 1] = 0;
	return o.n;
}

int dprintf(int fd, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vdprintf(fd, fmt, ap);
	va_end(ap);
	return r;
}

int __fbuffered(FILE *);

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
	struct out o = { .f = f, .fd = -1 };
	if (!__fbuffered(f))
		return vdprintf(fileno(f), fmt, ap);
	format(&o, fmt, ap);
	return ferror(f) ? -1 : (int)o.n;
}

int vprintf(const char *fmt, va_list ap)
{
	return vfprintf(stdout, fmt, ap);
}

int fprintf(FILE *f, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vfprintf(f, fmt, ap);
	va_end(ap);
	return r;
}

int printf(const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vfprintf(stdout, fmt, ap);
	va_end(ap);
	return r;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return r;
}
