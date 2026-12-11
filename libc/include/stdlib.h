#ifndef _STDLIB_H
#define _STDLIB_H

#include <stddef.h>

void exit(int) __attribute__((noreturn));
int atoi(const char *);
char *getenv(const char *);
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);

#endif
