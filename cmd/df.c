#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statfs.h>

static int human, all, types, inodes;
static unsigned long long unit = 1024;

static void cell(unsigned long long b)
{
	static const char units[] = "BKMGTPE";
	double v = b;
	int u = 0;
	if (!human) {
		printf(" %12llu", (b + unit - 1) / unit);
		return;
	}
	while (v >= 1024 && units[u + 1]) {
		v /= 1024;
		u++;
	}
	if (u && v < 10)
		printf(" %5.1f%c", v, units[u]);
	else
		printf(" %5.0f%c", v, units[u]);
}

static void line(const char *dev, const char *dir, const char *type)
{
	struct statfs s;
	unsigned long long size, avail, used;
	if (statfs(dir, &s) < 0)
		return;
	if (!all && !s.f_blocks)
		return;
	printf("%-20s", dev);
	if (types)
		printf(" %-8s", type);
	if (inodes) {
		printf(" %12lu %12lu %12lu", s.f_files, s.f_files - s.f_ffree, s.f_ffree);
		used = s.f_files - s.f_ffree;
		size = s.f_files;
		avail = s.f_ffree;
	} else {
		unsigned long long bs = s.f_frsize ? (unsigned long long)s.f_frsize : (unsigned long long)s.f_bsize;
		size = s.f_blocks * bs;
		avail = s.f_bavail * bs;
		used = (s.f_blocks - s.f_bfree) * bs;
		cell(size);
		cell(used);
		cell(avail);
	}
	if (used + avail)
		printf(" %4llu%%", (used * 100 + used + avail - 1) / (used + avail));
	else
		printf(" %5s", "-");
	printf(" %s\n", dir);
}

int main(int argc, char **argv)
{
	char buf[1024], *dev, *dir, *type, *save, (*ents)[3][256] = NULL;
	int c, n = 0, i, k;
	FILE *f;
	while ((c = getopt(argc, argv, "hakmTi")) != -1)
		switch (c) {
		case 'h': human = 1; break;
		case 'a': all = 1; break;
		case 'k': unit = 1024; break;
		case 'm': unit = 1 << 20; break;
		case 'T': types = 1; break;
		case 'i': inodes = 1; break;
		default:
			fprintf(stderr, "usage: df [-h] [-a] [-k] [-m] [-T] [-i] [FILE...]\n");
			return 2;
		}
	if (!(f = fopen("/proc/mounts", "r"))) {
		perror("df: /proc/mounts");
		return 1;
	}
	while (fgets(buf, sizeof buf, f))
		if ((dev = strtok_r(buf, " ", &save)) && (dir = strtok_r(NULL, " ", &save)) && (type = strtok_r(NULL, " ", &save))) {
			if (!(n & 63) && !(ents = realloc(ents, (n + 64) * sizeof *ents))) {
				perror("df");
				return 1;
			}
			snprintf(ents[n][0], 256, "%s", dev);
			snprintf(ents[n][1], 256, "%s", dir);
			snprintf(ents[n][2], 256, "%s", type);
			n++;
		}
	fclose(f);
	printf("%-20s", "Filesystem");
	if (types)
		printf(" %-8s", "Type");
	if (inodes)
		printf(" %12s %12s %12s IUse%% Mounted on\n", "Inodes", "IUsed", "IFree");
	else if (human)
		printf(" %6s %6s %6s  Use%% Mounted on\n", "Size", "Used", "Avail");
	else
		printf(" %12s %12s %12s  Use%% Mounted on\n", unit == 1024 ? "1K-blocks" : "1M-blocks", "Used", "Available");
	if (optind == argc) {
		for (i = 0; i < n; i++) {
			for (k = i + 1; k < n && strcmp(ents[k][1], ents[i][1]); k++)
				;
			if (k == n)
				line(ents[i][0], ents[i][1], ents[i][2]);
		}
		return 0;
	}
	for (c = 0; optind < argc; optind++) {
		struct stat st, mt;
		int best = -1;
		if (stat(argv[optind], &st) < 0) {
			fprintf(stderr, "df: %s: cannot open\n", argv[optind]);
			c = 1;
			continue;
		}
		for (i = 0; i < n; i++)
			if (stat(ents[i][1], &mt) == 0 && mt.st_dev == st.st_dev)
				best = i;
		if (best >= 0)
			line(ents[best][0], ents[best][1], ents[best][2]);
	}
	return c;
}
