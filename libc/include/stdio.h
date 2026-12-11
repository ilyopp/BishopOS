#ifndef _STDIO_H
#define _STDIO_H

#include <stddef.h>
#include <stdarg.h>

#define __printf(a, b) __attribute__((format(printf, a, b)))

int printf(const char *, ...) __printf(1, 2);
int dprintf(int, const char *, ...) __printf(2, 3);
int snprintf(char *, size_t, const char *, ...) __printf(3, 4);
int vdprintf(int, const char *, va_list);
int vsnprintf(char *, size_t, const char *, va_list);
int rename(const char *, const char *);

#endif
