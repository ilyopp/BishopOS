#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <errno.h>

#define SYS_read        0
#define SYS_write       1
#define SYS_open        2
#define SYS_close       3
#define SYS_dup2        33
#define SYS_fork        57
#define SYS_execve      59
#define SYS_wait4       61
#define SYS_sync        162
#define SYS_mount       165
#define SYS_reboot      169
#define SYS_sethostname 170
#define SYS_exit_group  231

static inline long __syscall(long n, long a, long b, long c, long d, long e, long f)
{
	register long r10 __asm__("r10") = d;
	register long r8 __asm__("r8") = e;
	register long r9 __asm__("r9") = f;
	long ret;
	__asm__ volatile ("syscall"
		: "=a"(ret)
		: "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
		: "rcx", "r11", "memory");
	return ret;
}

static inline long __ret(long r)
{
	if (r < 0 && r > -4096) {
		errno = -r;
		return -1;
	}
	return r;
}

#define syscall0(n)             __ret(__syscall(n, 0, 0, 0, 0, 0, 0))
#define syscall1(n, a)          __ret(__syscall(n, (long)(a), 0, 0, 0, 0, 0))
#define syscall2(n, a, b)       __ret(__syscall(n, (long)(a), (long)(b), 0, 0, 0, 0))
#define syscall3(n, a, b, c)    __ret(__syscall(n, (long)(a), (long)(b), (long)(c), 0, 0, 0))
#define syscall4(n, a, b, c, d) __ret(__syscall(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0))
#define syscall5(n, a, b, c, d, e) \
	__ret(__syscall(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), 0))

#endif
