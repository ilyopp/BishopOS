#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include "syscall.h"

int stat(const char *path, struct stat *st)
{
	return syscall2(SYS_stat, path, st);
}

int lstat(const char *path, struct stat *st)
{
	return syscall2(SYS_lstat, path, st);
}

int fstat(int fd, struct stat *st)
{
	return syscall2(SYS_fstat, fd, st);
}

int mkdir(const char *path, mode_t mode)
{
	return syscall2(SYS_mkdir, path, mode);
}

int rmdir(const char *path)
{
	return syscall1(SYS_rmdir, path);
}

int unlink(const char *path)
{
	return syscall1(SYS_unlink, path);
}

ssize_t readlink(const char *path, char *buf, size_t size)
{
	return syscall3(SYS_readlink, path, buf, size);
}

int chdir(const char *path)
{
	return syscall1(SYS_chdir, path);
}

char *getcwd(char *buf, size_t size)
{
	return syscall2(SYS_getcwd, buf, size) < 0 ? NULL : buf;
}

int mount(const char *src, const char *target, const char *type,
	  unsigned long flags, const void *data)
{
	return syscall5(SYS_mount, src, target, type, flags, data);
}

int umount2(const char *target, int flags)
{
	return syscall2(SYS_umount2, target, flags);
}

int umount(const char *target)
{
	return umount2(target, 0);
}
