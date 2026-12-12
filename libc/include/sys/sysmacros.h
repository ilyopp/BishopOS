#ifndef _SYS_SYSMACROS_H
#define _SYS_SYSMACROS_H

#define major(d) ((unsigned)((((unsigned long long)(d) >> 8) & 0xfff) | (((unsigned long long)(d) >> 32) & ~0xfffULL)))
#define minor(d) ((unsigned)(((unsigned long long)(d) & 0xff) | (((unsigned long long)(d) >> 12) & ~0xffULL)))
#define makedev(x, y) \
	((((unsigned long long)(x) & 0xfffULL) << 8) | (((unsigned long long)(x) & ~0xfffULL) << 32) | \
	 ((unsigned long long)(y) & 0xffULL) | (((unsigned long long)(y) & ~0xffULL) << 12))

#endif
