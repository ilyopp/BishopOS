#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>
#include <sys/types.h>

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

extern char **environ;

ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
ssize_t pread(int, void *, size_t, off_t);
ssize_t pwrite(int, const void *, size_t, off_t);
int close(int);
int dup(int);
int dup2(int, int);
int pipe(int[2]);
pid_t fork(void);
int execve(const char *, char *const[], char *const[]);
void _exit(int) __attribute__((noreturn));
pid_t getpid(void);
pid_t getppid(void);
int setpgid(pid_t, pid_t);
pid_t getpgid(pid_t);
pid_t getpgrp(void);
pid_t tcgetpgrp(int);
int tcsetpgrp(int, pid_t);
int execvp(const char *, char *const[]);
int klogctl(int, char *, int);
pid_t setsid(void);
pid_t getsid(pid_t);
int unlinkat(int, const char *, int);
int chdir(const char *);
int fchdir(int);
char *getcwd(char *, size_t);
int rmdir(const char *);
int chroot(const char *);
int unlink(const char *);
int link(const char *, const char *);
int symlink(const char *, const char *);
off_t lseek(int, off_t, int);
int getopt(int, char *const[], const char *);
extern char *optarg;
extern int optind, opterr, optopt;
ssize_t readlink(const char *, char *, size_t);
int isatty(int);
int access(const char *, int);
unsigned int getuid(void);
unsigned int geteuid(void);
unsigned int getgid(void);
unsigned int getegid(void);
int getgroups(int, gid_t *);
int setuid(uid_t);
int setgid(gid_t);
int setgroups(size_t, const gid_t *);
void sync(void);
int fsync(int);
int nice(int);
int ftruncate(int, off_t);
int fchown(int, unsigned int, unsigned int);
int chown(const char *, unsigned int, unsigned int);
int lchown(const char *, unsigned int, unsigned int);
int sethostname(const char *, size_t);
int gethostname(char *, size_t);

unsigned sleep(unsigned);

long syscall(long, ...);

#endif
