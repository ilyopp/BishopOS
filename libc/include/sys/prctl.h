#ifndef _SYS_PRCTL_H
#define _SYS_PRCTL_H

#define PR_SET_NO_NEW_PRIVS 38

int prctl(int, unsigned long, unsigned long, unsigned long, unsigned long);

#endif
