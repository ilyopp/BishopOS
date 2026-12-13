#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/reboot.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include "syscall.h"

int errno;
char **environ;

ssize_t read(int fd, void *buf, size_t n)
{
	return syscall3(SYS_read, fd, buf, n);
}

ssize_t write(int fd, const void *buf, size_t n)
{
	return syscall3(SYS_write, fd, buf, n);
}

ssize_t pread(int fd, void *buf, size_t n, off_t off)
{
	return syscall4(SYS_pread64, fd, buf, n, off);
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t off)
{
	return syscall4(SYS_pwrite64, fd, buf, n, off);
}

int open(const char *path, int flags, ...)
{
	mode_t mode = 0;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		va_end(ap);
	}
	return syscall3(SYS_open, path, flags, mode);
}

int fcntl(int fd, int cmd, ...)
{
	va_list ap;
	long arg;
	va_start(ap, cmd);
	arg = va_arg(ap, long);
	va_end(ap);
	return syscall3(SYS_fcntl, fd, cmd, arg);
}

int close(int fd)
{
	return syscall1(SYS_close, fd);
}

int dup(int fd)
{
	return syscall1(SYS_dup, fd);
}

int dup2(int old, int new)
{
	return syscall2(SYS_dup2, old, new);
}

int pipe(int fds[2])
{
	return syscall1(SYS_pipe, fds);
}

int ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	void *arg;
	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	return syscall3(SYS_ioctl, fd, req, arg);
}

int isatty(int fd)
{
	char t[64];
	return ioctl(fd, TCGETS, t) == 0;
}

pid_t fork(void)
{
	return syscall0(SYS_fork);
}

int execve(const char *path, char *const argv[], char *const envp[])
{
	return syscall3(SYS_execve, path, argv, envp);
}

pid_t waitpid(pid_t pid, int *status, int options)
{
	return syscall4(SYS_wait4, pid, status, options, 0);
}

pid_t wait4(pid_t pid, int *status, int options, struct rusage *ru)
{
	return syscall4(SYS_wait4, pid, status, options, ru);
}

void _exit(int code)
{
	for (;;)
		__syscall(SYS_exit_group, code, 0, 0, 0, 0, 0);
}

unsigned int getuid(void)
{
	return __syscall(SYS_getuid, 0, 0, 0, 0, 0, 0);
}

unsigned int geteuid(void)
{
	return __syscall(107, 0, 0, 0, 0, 0, 0);
}

unsigned int getgid(void)
{
	return __syscall(104, 0, 0, 0, 0, 0, 0);
}

unsigned int getegid(void)
{
	return __syscall(108, 0, 0, 0, 0, 0, 0);
}

static int idcall(long nr, long a, long b)
{
	long r = __syscall(nr, a, b, 0, 0, 0, 0);
	if (r < 0) {
		errno = -r;
		return -1;
	}
	return 0;
}

int prctl(int op, unsigned long a, unsigned long b, unsigned long c, unsigned long d)
{
	long r = __syscall(157, op, a, b, c, d, 0);
	if (r < 0) {
		errno = -r;
		return -1;
	}
	return r;
}

int setuid(uid_t uid)
{
	return idcall(105, uid, 0);
}

int setgid(gid_t gid)
{
	return idcall(106, gid, 0);
}

int setgroups(size_t size, const gid_t *list)
{
	return idcall(116, size, (long)list);
}

int getgroups(int size, gid_t *list)
{
	long r = __syscall(115, size, (long)list, 0, 0, 0, 0);
	if (r < 0) {
		errno = -r;
		return -1;
	}
	return r;
}

pid_t getpid(void)
{
	return syscall0(SYS_getpid);
}

pid_t setsid(void)
{
	return syscall0(SYS_setsid);
}

pid_t getsid(pid_t pid)
{
	return syscall1(SYS_getsid, pid);
}

void sync(void)
{
	__syscall(SYS_sync, 0, 0, 0, 0, 0, 0);
}

int sethostname(const char *name, size_t len)
{
	return syscall2(SYS_sethostname, name, len);
}

int uname(struct utsname *u)
{
	return syscall1(SYS_uname, u);
}

int reboot(int cmd)
{
	return syscall4(SYS_reboot, 0xfee1dead, 672274793, cmd, 0);
}

pid_t getppid(void)
{
	return syscall0(SYS_getppid);
}

int setpgid(pid_t pid, pid_t pgid)
{
	return syscall2(SYS_setpgid, pid, pgid);
}

pid_t getpgid(pid_t pid)
{
	return syscall1(SYS_getpgid, pid);
}

pid_t getpgrp(void)
{
	return getpgid(0);
}

pid_t tcgetpgrp(int fd)
{
	int pg;
	return ioctl(fd, TIOCGPGRP, &pg) < 0 ? -1 : pg;
}

int tcsetpgrp(int fd, pid_t pg)
{
	int v = pg;
	return ioctl(fd, TIOCSPGRP, &v);
}

int klogctl(int type, char *buf, int len)
{
	return syscall3(SYS_syslog, type, buf, len);
}

int execvp(const char *file, char *const argv[])
{
	const char *path = getenv("PATH"), *p, *e;
	char buf[4096];
	int saw_eacces = 0;
	size_t len;
	if (strchr(file, '/'))
		return execve(file, argv, environ);
	if (!path)
		path = "/bin:/usr/bin";
	for (p = path;; p = e + 1) {
		e = strchr(p, ':');
		len = e ? (size_t)(e - p) : strlen(p);
		if (snprintf(buf, sizeof buf, "%.*s%s%s", (int)len, p, len ? "/" : "", file) < (int)sizeof buf) {
			execve(buf, argv, environ);
			if (errno == EACCES)
				saw_eacces = 1;
			else if (errno != ENOENT && errno != ENOTDIR)
				return -1;
		}
		if (!e)
			break;
	}
	errno = saw_eacces ? EACCES : ENOENT;
	return -1;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	long r = __syscall(SYS_mmap, (long)addr, len, prot, flags, fd, off);
	if (r < 0 && r > -4096) {
		errno = -r;
		return MAP_FAILED;
	}
	return (void *)r;
}

int munmap(void *addr, size_t len)
{
	return syscall2(SYS_munmap, addr, len);
}

int mprotect(void *addr, size_t len, int prot)
{
	return syscall3(SYS_mprotect, addr, len, prot);
}

ssize_t getrandom(void *buf, size_t len, unsigned flags)
{
	return syscall3(318, buf, len, flags);
}

int getentropy(void *buf, size_t len)
{
	unsigned char *p = buf;
	if (len > 256) {
		errno = EIO;
		return -1;
	}
	while (len) {
		ssize_t n = getrandom(p, len, 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += n;
		len -= n;
	}
	return 0;
}

long syscall(long n, ...)
{
	va_list ap;
	long a, b, c, d, e, f;
	va_start(ap, n);
	a = va_arg(ap, long), b = va_arg(ap, long), c = va_arg(ap, long);
	d = va_arg(ap, long), e = va_arg(ap, long), f = va_arg(ap, long);
	va_end(ap);
	return syscall6(n, a, b, c, d, e, f);
}

int gethostname(char *name, size_t len)
{
	struct utsname u;
	size_t l;
	if (uname(&u) < 0)
		return -1;
	l = strlen(u.nodename);
	if (l >= len) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(name, u.nodename, l + 1);
	return 0;
}
