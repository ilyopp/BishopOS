#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>
#include <sys/types.h>

extern char **environ;

ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
int close(int);
int dup2(int, int);
pid_t fork(void);
int execve(const char *, char *const[], char *const[]);
void _exit(int) __attribute__((noreturn));
void sync(void);
int sethostname(const char *, size_t);

#endif
