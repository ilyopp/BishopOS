#ifndef _STDLIB_H
#define _STDLIB_H

#include <stddef.h>

void exit(int) __attribute__((noreturn));
int atoi(const char *);
char *getenv(const char *);

#endif
