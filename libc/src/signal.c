#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include "syscall.h"

#define SA_RESTORER 0x04000000

void __restore_rt(void);

struct ksigaction {
	sighandler_t handler;
	unsigned long flags;
	void (*restorer)(void);
	unsigned long mask;
};

int sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
	struct ksigaction k, ko;
	long r;
	if (act) {
		k.handler = act->sa_handler;
		k.flags = act->sa_flags | SA_RESTORER;
		k.restorer = __restore_rt;
		k.mask = act->sa_mask;
	}
	r = syscall4(SYS_rt_sigaction, sig, act ? &k : NULL, old ? &ko : NULL, 8);
	if (r == 0 && old) {
		old->sa_handler = ko.handler;
		old->sa_flags = ko.flags & ~SA_RESTORER;
		old->sa_mask = ko.mask;
	}
	return r;
}

sighandler_t signal(int sig, sighandler_t handler)
{
	struct sigaction a = { handler, SA_RESTART, 0 }, o;
	if (sigaction(sig, &a, &o) < 0)
		return SIG_ERR;
	return o.sa_handler;
}

int kill(pid_t pid, int sig)
{
	return syscall2(SYS_kill, pid, sig);
}

int sigemptyset(sigset_t *set)
{
	*set = 0;
	return 0;
}

int sigfillset(sigset_t *set)
{
	*set = ~0UL;
	return 0;
}

int sigaddset(sigset_t *set, int sig)
{
	if (sig < 1 || sig > 64) {
		errno = EINVAL;
		return -1;
	}
	*set |= 1UL << (sig - 1);
	return 0;
}

int sigdelset(sigset_t *set, int sig)
{
	if (sig < 1 || sig > 64) {
		errno = EINVAL;
		return -1;
	}
	*set &= ~(1UL << (sig - 1));
	return 0;
}

int sigismember(const sigset_t *set, int sig)
{
	return sig >= 1 && sig <= 64 && (*set >> (sig - 1)) & 1;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *old)
{
	return syscall4(SYS_rt_sigprocmask, how, set, old, 8);
}

int sigsuspend(const sigset_t *mask)
{
	return syscall2(SYS_rt_sigsuspend, mask, 8);
}

int raise(int sig)
{
	return kill(getpid(), sig);
}
