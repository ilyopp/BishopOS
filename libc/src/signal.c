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
