#include <time.h>
#include "syscall.h"

int clock_gettime(int clock, struct timespec *ts)
{
	return syscall2(SYS_clock_gettime, clock, ts);
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
	return syscall2(SYS_nanosleep, req, rem);
}
