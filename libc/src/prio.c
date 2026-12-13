#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>
#include <sys/resource.h>
#include "syscall.h"

int getpriority(int which, id_t who)
{
	long r = __syscall(SYS_getpriority, which, (long)who, 0, 0, 0, 0);
	if (r < 0 && r > -4096) {
		errno = (int)-r;
		return -1;
	}
	return 20 - (int)r;
}

int setpriority(int which, id_t who, int prio)
{
	return syscall3(SYS_setpriority, which, who, prio);
}

int nice(int inc)
{
	int cur;
	errno = 0;
	cur = getpriority(PRIO_PROCESS, 0);
	if (cur == -1 && errno)
		return -1;
	if (setpriority(PRIO_PROCESS, 0, cur + inc) < 0)
		return -1;
	return getpriority(PRIO_PROCESS, 0);
}

int fallocate(int fd, int mode, off_t off, off_t len)
{
	return syscall4(SYS_fallocate, fd, mode, off, len);
}

int getrusage(int who, struct rusage *ru)
{
	return syscall2(SYS_getrusage, who, ru);
}

int prlimit(pid_t pid, int res, const struct rlimit *new, struct rlimit *old)
{
	return syscall4(SYS_prlimit64, pid, res, new, old);
}

int getrlimit(int res, struct rlimit *old)
{
	return prlimit(0, res, NULL, old);
}

int setrlimit(int res, const struct rlimit *new)
{
	return prlimit(0, res, new, NULL);
}
