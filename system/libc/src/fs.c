#include <fcntl.h>
#include <stdarg.h>
#include <sys/statfs.h>
#include <stdio.h>
#include <unistd.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sched.h>
#include <sys/stat.h>
#include <time.h>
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

int mknod(const char *path, mode_t mode, dev_t dev)
{
	return syscall3(SYS_mknod, path, mode, dev);
}

int mkfifo(const char *path, mode_t mode)
{
	return mknod(path, (mode & 07777) | 0010000, 0);
}

int mkdir(const char *path, mode_t mode)
{
	return syscall2(SYS_mkdir, path, mode);
}

int rename(const char *from, const char *to)
{
	return syscall2(SYS_rename, from, to);
}

int flock(int fd, int op)
{
	return syscall2(SYS_flock, fd, op);
}

int ftruncate(int fd, off_t size)
{
	return syscall2(SYS_ftruncate, fd, size);
}

int fsync(int fd)
{
	return syscall1(SYS_fsync, fd);
}

int fchmod(int fd, mode_t mode)
{
	return syscall2(SYS_fchmod, fd, mode);
}

int fchown(int fd, unsigned int uid, unsigned int gid)
{
	return syscall3(SYS_fchown, fd, uid, gid);
}

int chown(const char *path, unsigned int uid, unsigned int gid)
{
	return syscall3(SYS_chown, path, uid, gid);
}

int lchown(const char *path, unsigned int uid, unsigned int gid)
{
	return syscall3(SYS_lchown, path, uid, gid);
}

int access(const char *path, int mode)
{
	return syscall2(SYS_access, path, mode);
}

mode_t umask(mode_t mask)
{
	return __syscall(SYS_umask, mask, 0, 0, 0, 0, 0);
}

int rmdir(const char *path)
{
	return syscall1(SYS_rmdir, path);
}

int chroot(const char *path)
{
	return syscall1(SYS_chroot, path);
}

int statfs(const char *path, struct statfs *buf)
{
	return syscall2(SYS_statfs, path, buf);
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

int fchdir(int fd)
{
	return syscall1(81, fd);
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

int unshare(int flags)
{
	return syscall1(SYS_unshare, flags);
}

int umount2(const char *target, int flags)
{
	return syscall2(SYS_umount2, target, flags);
}

int umount(const char *target)
{
	return umount2(target, 0);
}

int link(const char *from, const char *to)
{
	return syscall2(SYS_link, from, to);
}

int symlink(const char *target, const char *path)
{
	return syscall2(SYS_symlink, target, path);
}

int chmod(const char *path, mode_t mode)
{
	return syscall2(SYS_chmod, path, mode);
}

int utimensat(int dirfd, const char *path, const struct timespec *ts, int flags)
{
	return syscall4(SYS_utimensat, dirfd, path, ts, flags);
}

off_t lseek(int fd, off_t off, int whence)
{
	return syscall3(SYS_lseek, fd, off, whence);
}

int fstatat(int dir, const char *path, struct stat *st, int flags)
{
	return syscall4(SYS_newfstatat, dir, path, st, flags);
}

int openat(int dir, const char *path, int flags, ...)
{
	mode_t mode = 0;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		va_end(ap);
	}
	return syscall4(SYS_openat, dir, path, flags, mode);
}

int unlinkat(int dir, const char *path, int flags)
{
	return syscall3(SYS_unlinkat, dir, path, flags);
}
