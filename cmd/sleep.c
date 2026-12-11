#include <errno.h>
#include <stdio.h>
#include <time.h>

int main(int argc, char **argv)
{
	struct timespec ts, rem;
	double total = 0, v, frac;
	const char *p;
	int i;
	if (argc < 2) {
		dprintf(2, "sleep: missing operand\nTry 'sleep --help' for more information.\n");
		return 1;
	}
	for (i = 1; i < argc; i++) {
		p = argv[i];
		v = 0;
		if (!(*p >= '0' && *p <= '9') && !(*p == '.' && p[1] >= '0' && p[1] <= '9'))
			goto bad;
		while (*p >= '0' && *p <= '9')
			v = v * 10 + *p++ - '0';
		if (*p == '.') {
			for (p++, frac = 0.1; *p >= '0' && *p <= '9'; p++, frac /= 10)
				v += (*p - '0') * frac;
		}
		switch (*p) {
		case 0: case 's': break;
		case 'm': v *= 60; break;
		case 'h': v *= 3600; break;
		case 'd': v *= 86400; break;
		default: goto bad;
		}
		if (*p && p[1])
			goto bad;
		total += v;
		continue;
bad:
		dprintf(2, "sleep: invalid time interval '%s'\nTry 'sleep --help' for more information.\n", argv[i]);
		return 1;
	}
	ts.tv_sec = (time_t)total;
	ts.tv_nsec = (long)((total - (double)ts.tv_sec) * 1e9);
	while (nanosleep(&ts, &rem) < 0 && errno == EINTR)
		ts = rem;
	return 0;
}
