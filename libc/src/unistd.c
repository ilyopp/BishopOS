#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/mount.h>
#include <sys/reboot.h>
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

int close(int fd)
{
	return syscall1(SYS_close, fd);
}

int dup2(int old, int new)
{
	return syscall2(SYS_dup2, old, new);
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

void sync(void)
{
	__syscall(SYS_sync, 0, 0, 0, 0, 0, 0);
}

int sethostname(const char *name, size_t len)
{
	return syscall2(SYS_sethostname, name, len);
}

int mount(const char *src, const char *target, const char *type,
	  unsigned long flags, const void *data)
{
	return syscall5(SYS_mount, src, target, type, flags, data);
}

int reboot(int cmd)
{
	return syscall4(SYS_reboot, 0xfee1dead, 672274793, cmd, 0);
}
