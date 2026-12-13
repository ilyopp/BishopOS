#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct snap {
	unsigned long long cpu[8], pgin, pgout, swin, swout, intr, ctxt;
	unsigned long running, blocked;
};

static unsigned long long field(const char *buf, const char *name)
{
	const char *p = strstr(buf, name);
	return p ? strtoull(p + strlen(name), NULL, 10) : 0;
}

static void slurp(const char *path, char *buf, size_t n)
{
	FILE *f = fopen(path, "r");
	size_t got = f ? fread(buf, 1, n - 1, f) : 0;
	if (f)
		fclose(f);
	buf[got] = 0;
}

static void take(struct snap *s)
{
	static char buf[1 << 16];
	char *p;
	int i;
	slurp("/proc/stat", buf, sizeof buf);
	p = buf + 3;
	for (i = 0; i < 8; i++)
		s->cpu[i] = strtoull(p, &p, 10);
	s->intr = field(buf, "\nintr ");
	s->ctxt = field(buf, "\nctxt ");
	s->running = (unsigned long)field(buf, "procs_running ");
	s->blocked = (unsigned long)field(buf, "procs_blocked ");
	slurp("/proc/vmstat", buf, sizeof buf);
	s->pgin = field(buf, "pgpgin ");
	s->pgout = field(buf, "pgpgout ");
	s->swin = field(buf, "pswpin ");
	s->swout = field(buf, "pswpout ");
}

int main(int argc, char **argv)
{
	static char mem[8192];
	struct snap a, b;
	double delay = argc > 1 ? atof(argv[1]) : 0;
	long count = argc > 2 ? atol(argv[2]) : delay > 0 ? -1 : 1, k;
	take(&a);
	memset(&b, 0, sizeof b);
	printf("procs -----------memory---------- ---swap-- -----io---- -system-- ------cpu-----\n");
	printf(" r  b   swpd   free   buff  cache   si   so    bi    bo   in   cs us sy id wa st\n");
	for (k = 0; count < 0 || k < count; k++) {
		unsigned long long d[8], tot = 0, secs;
		int i;
		struct timespec ts = { (time_t)delay, (long)((delay - (time_t)delay) * 1e9) };
		if (k) {
			nanosleep(&ts, NULL);
			b = a;
			take(&a);
		}
		if (k)
			secs = delay >= 1 ? (unsigned long long)delay : 1;
		else {
			char up[64];
			slurp("/proc/uptime", up, sizeof up);
			secs = strtoull(up, NULL, 10);
			if (!secs)
				secs = 1;
		}
		for (i = 0; i < 8; i++)
			tot += d[i] = a.cpu[i] - b.cpu[i];
		if (!tot)
			tot = 1;
		slurp("/proc/meminfo", mem, sizeof mem);
		printf("%2lu %2lu %6llu %6llu %6llu %6llu %4llu %4llu %5llu %5llu %4llu %4llu %2llu %2llu %2llu %2llu %2llu\n",
		       a.running, a.blocked, field(mem, "SwapTotal:") - field(mem, "SwapFree:"), field(mem, "MemFree:"),
		       field(mem, "Buffers:"), field(mem, "Cached:") + field(mem, "SReclaimable:"),
		       (a.swin - b.swin) * 4 / secs, (a.swout - b.swout) * 4 / secs, (a.pgin - b.pgin) / secs,
		       (a.pgout - b.pgout) / secs, (a.intr - b.intr) / secs, (a.ctxt - b.ctxt) / secs, (d[0] + d[1]) * 100 / tot,
		       (d[2] + d[5] + d[6]) * 100 / tot, d[3] * 100 / tot, d[4] * 100 / tot, d[7] * 100 / tot);
		fflush(stdout);
	}
	return 0;
}
