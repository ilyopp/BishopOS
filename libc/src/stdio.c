#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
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

char *__fmt_fp(long double, char, int, int);
int __fp_neg(long double);
char *__fmt_hex(double, int, int, int);

static void format(struct out *o, const char *f, va_list ap)
{
	char num[72], *fp;
	const char *s, *pre;
	unsigned long u;
	size_t len, i;
	int left, zero, plus, space, alt, width, lng, sign, base, fill, prec, upper, zeros;

	for (; *f; f++) {
		if (*f != '%') {
			emit(o, *f);
			continue;
		}
		left = zero = plus = space = alt = width = lng = sign = upper = zeros = 0;
		prec = -1;
		base = 10;
		pre = "";
		fp = NULL;
		for (f++;; f++) {
			if (*f == '-')
				left = 1;
			else if (*f == '0')
				zero = 1;
			else if (*f == '+')
				plus = 1;
			else if (*f == ' ')
				space = 1;
			else if (*f == '#')
				alt = 1;
			else
				break;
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
		for (;; f++) {
			if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't')
				lng = 1;
			else if (*f == 'L')
				lng = 2;
			else if (*f == 'h')
				lng = lng < 0 ? -2 : -1;
			else
				break;
		}
		if (left)
			zero = 0;
		switch (*f) {
		case '\0':
			return;
		case 'c':
			num[0] = (char)va_arg(ap, int);
			s = num;
			len = 1;
			zero = 0;
			break;
		case 's':
			s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			for (len = 0; s[len] && (prec < 0 || len < (size_t)prec); len++)
				;
			zero = 0;
			break;
		case 'd':
		case 'i': {
			long v = lng > 0 ? va_arg(ap, long) : va_arg(ap, int);
			if (lng == -1)
				v = (short)v;
			else if (lng == -2)
				v = (signed char)v;
			sign = v < 0 ? '-' : plus ? '+' : space ? ' ' : 0;
			u = v < 0 ? -(unsigned long)v : (unsigned long)v;
			goto number;
		}
		case 'f':
		case 'F':
		case 'e':
		case 'E':
		case 'g':
		case 'G':
		case 'a':
		case 'A': {
			long double v = lng == 2 ? va_arg(ap, long double) : va_arg(ap, double);
			int neg = __fp_neg(v);
			sign = neg ? '-' : plus ? '+' : space ? ' ' : 0;
			fp = (*f | 32) == 'a' && v - v == 0 ? __fmt_hex(v, *f == 'A', prec, alt) : __fmt_fp(v, *f == 'a' ? 'f' : *f == 'A' ? 'F' : *f, prec, alt);
			s = fp ? fp : "";
			if (fp && fp[0] == '0' && (fp[1] | 32) == 'x') {
				pre = fp[1] == 'X' ? "0X" : "0x";
				s += 2;
			}
			len = strlen(s);
			if (v != v || v - v != 0)
				zero = 0;
			break;
		}
		case 'p':
			u = (unsigned long)va_arg(ap, void *);
			if (!u) {
				s = "(nil)";
				len = 5;
				zero = 0;
				break;
			}
			sign = plus ? '+' : space ? ' ' : 0;
			base = 16;
			pre = "0x";
			goto number;
		case 'X':
		case 'x':
			upper = *f == 'X';
			base = 16;
			goto unsigned_arg;
		case 'o':
			base = 8;
			goto unsigned_arg;
		case 'u':
		unsigned_arg:
			u = lng > 0 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
			if (lng == -1)
				u = (unsigned short)u;
			else if (lng == -2)
				u = (unsigned char)u;
			if (alt && u && base == 16)
				pre = upper ? "0X" : "0x";
		number:
			len = utoa(num + sizeof num, u, base);
			s = num + sizeof num - len;
			if (upper)
				for (i = 0; i < len; i++)
					if (num[sizeof num - len + i] >= 'a')
						num[sizeof num - len + i] -= 32;
			if (prec >= 0) {
				zero = 0;
				if (!prec && !u)
					len = 0;
				if ((size_t)prec > len)
					zeros = prec - (int)len;
			}
			if (alt && base == 8 && !zeros && (!len || *s != '0'))
				zeros = 1;
			break;
		default:
			emit(o, *f);
			continue;
		}
		fill = width - (int)len - zeros - (sign != 0) - (int)strlen(pre);
		if (!left && !zero)
			pad(o, fill, ' ');
		if (sign)
			emit(o, sign);
		for (i = 0; pre[i]; i++)
			emit(o, pre[i]);
		if (!left && zero)
			pad(o, fill, '0');
		pad(o, zeros, '0');
		for (i = 0; i < len; i++)
			emit(o, s[i]);
		if (left)
			pad(o, fill, ' ');
		free(fp);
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

int vsprintf(char *buf, const char *fmt, va_list ap)
{
	return vsnprintf(buf, 0x7fffffff, fmt, ap);
}

int sprintf(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(buf, 0x7fffffff, fmt, ap);
	va_end(ap);
	return n;
}

void perror(const char *s)
{
	if (s && *s)
		dprintf(2, "%s: %s\n", s, strerror(errno));
	else
		dprintf(2, "%s\n", strerror(errno));
}
