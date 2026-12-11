#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/ioctl.h>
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

void _exit(int code)
{
	for (;;)
		__syscall(SYS_exit_group, code, 0, 0, 0, 0, 0);
}

unsigned int getuid(void)
{
	return __syscall(SYS_getuid, 0, 0, 0, 0, 0, 0);
}

pid_t getpid(void)
{
	return syscall0(SYS_getpid);
}

pid_t setsid(void)
{
	return syscall0(SYS_setsid);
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
