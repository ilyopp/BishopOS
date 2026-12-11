#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int shift = 10, human;

static unsigned long field(const char *buf, const char *name)
{
	const char *p = strstr(buf, name);
	return p ? strtoul(p + strlen(name), NULL, 10) : 0;
}

static void cell(unsigned long kib)
{
	static const char units[] = "KMGTPE";
	char out[32];
	double v = kib;
	int u = 0;
	if (!human) {
		unsigned long long b = (unsigned long long)kib << 10;
		printf("%12llu", b >> shift);
		return;
	}
	if (!kib) {
		printf("%12s", "0B");
		return;
	}
	while (v >= 1024 && units[u + 1]) {
		v /= 1024;
		u++;
	}
	if (v < 10)
		snprintf(out, sizeof out, "%d.%d%ci", (int)(v * 10 + 0.5) / 10, (int)(v * 10 + 0.5) % 10, units[u]);
	else
		snprintf(out, sizeof out, "%d%ci", (int)v, units[u]);
	printf("%12s", out);
}

int main(int argc, char **argv)
{
	char buf[8192];
	unsigned long total, freem, avail, cache, shared, stotal, sfree;
	ssize_t n;
	int c, fd;
	argv[0] = "free";
	while ((c = getopt(argc, argv, "bkmgh")) != -1) {
		switch (c) {
		case 'b': shift = 0; break;
		case 'k': shift = 10; break;
		case 'm': shift = 20; break;
		case 'g': shift = 30; break;
		case 'h': human = 1; break;
		default:
			dprintf(2, "Try 'free --help' for more information.\n");
			return 1;
		}
	}
	fd = open("/proc/meminfo", O_RDONLY);
	if (fd < 0 || (n = read(fd, buf, sizeof buf - 1)) <= 0) {
		dprintf(2, "free: /proc/meminfo: %s\n", strerror(errno));
		return 1;
	}
	buf[n] = 0;
	close(fd);
	total = field(buf, "MemTotal:");
	freem = field(buf, "MemFree:");
	avail = strstr(buf, "MemAvailable:") ? field(buf, "MemAvailable:") : freem;
	cache = field(buf, "Buffers:") + field(buf, "\nCached:") + field(buf, "SReclaimable:");
	shared = field(buf, "Shmem:");
	stotal = field(buf, "SwapTotal:");
	sfree = field(buf, "SwapFree:");
	if (avail > total)
		avail = freem;
	printf("%-8s%12s%12s%12s%12s%12s%12s\n", "", "total", "used", "free", "shared", "buff/cache", "available");
	printf("%-8s", "Mem:");
	cell(total);
	cell(total - avail);
	cell(freem);
	cell(shared);
	cell(cache);
	cell(avail);
	printf("\n%-8s", "Swap:");
	cell(stotal);
	cell(stotal - sfree);
	cell(sfree);
	printf("\n");
	return 0;
}
