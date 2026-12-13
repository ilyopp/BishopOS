#include <blkid.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fs, bytes, noheading, paths, nodeps;
static char mounts[64][2][256];
static int nmounts;

static void slurp(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t n = f ? fread(buf, 1, size - 1, f) : 0;
	if (f)
		fclose(f);
	buf[n] = 0;
	while (n && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		buf[--n] = 0;
}

static void load_mounts(void)
{
	char line[1024], *dev, *dir, *save;
	FILE *f = fopen("/proc/mounts", "r");
	while (f && nmounts < 64 && fgets(line, sizeof line, f))
		if ((dev = strtok_r(line, " ", &save)) && (dir = strtok_r(NULL, " ", &save)) && !strncmp(dev, "/dev/", 5)) {
			snprintf(mounts[nmounts][0], 256, "%s", dev + 5);
			snprintf(mounts[nmounts][1], 256, "%s", dir);
			nmounts++;
		}
	if (f)
		fclose(f);
	f = fopen("/proc/swaps", "r");
	while (f && nmounts < 64 && fgets(line, sizeof line, f))
		if ((dev = strtok_r(line, " \t", &save)) && !strncmp(dev, "/dev/", 5)) {
			snprintf(mounts[nmounts][0], 256, "%s", dev + 5);
			snprintf(mounts[nmounts][1], 256, "[SWAP]");
			nmounts++;
		}
	if (f)
		fclose(f);
}

static const char *mountpoint(const char *name)
{
	int i;
	for (i = 0; i < nmounts; i++)
		if (!strcmp(mounts[i][0], name))
			return mounts[i][1];
	return "";
}

static void size(unsigned long long b, char *out, size_t n)
{
	static const char units[] = "BKMGTPE";
	double v = b;
	int u = 0;
	if (bytes) {
		snprintf(out, n, "%llu", b);
		return;
	}
	while (v >= 1024 && units[u + 1]) {
		v /= 1024;
		u++;
	}
	if (u && v < 1000 && (int)(v * 10 + 0.5) % 10)
		snprintf(out, n, "%.1f%c", v, units[u]);
	else
		snprintf(out, n, "%.0f%c", v, units[u]);
}

static void row(const char *sys, const char *name, const char *prefix, const char *type)
{
	char path[512], buf[64], dev[32], sz[32], label[64], uuid[40], fstype[8], full[300];
	snprintf(path, sizeof path, "%s/size", sys);
	slurp(path, buf, sizeof buf);
	size(strtoull(buf, NULL, 10) * 512, sz, sizeof sz);
	snprintf(full, sizeof full, "%s%s", paths ? "/dev/" : "", name);
	if (fs) {
		snprintf(path, sizeof path, "/dev/%s", name);
		blk_probe(path, fstype, label, uuid);
		printf("%s%-*s %-6s %-16s %-36s %s\n", prefix, *prefix ? 14 : 16,
		       full, fstype, label, uuid, mountpoint(name));
		return;
	}
	snprintf(path, sizeof path, "%s/dev", sys);
	slurp(path, dev, sizeof dev);
	snprintf(path, sizeof path, "%s/removable", sys);
	slurp(path, buf, sizeof buf);
	int rm = !strcmp(buf, "1");
	snprintf(path, sizeof path, "%s/ro", sys);
	slurp(path, buf, sizeof buf);
	printf("%s%-*s %7s %2d %6s %2d %-4s %s\n", prefix, *prefix ? 14 : 16,
	       full, dev, rm, sz, !strcmp(buf, "1"), type, mountpoint(name));
}

static int cmp(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	size_t lx = strlen(x), ly = strlen(y);
	return lx != ly && !strncmp(x, y, lx < ly ? lx : ly) ? (int)(lx - ly) : strcmp(x, y);
}

static void disk(const char *name)
{
	char sys[300], path[600], *parts[256];
	DIR *d;
	struct dirent *e;
	int n = 0, i;
	snprintf(sys, sizeof sys, "/sys/block/%s", name);
	row(sys, name, "", !strncmp(name, "loop", 4) ? "loop" : !strncmp(name, "sr", 2) ? "rom" : "disk");
	if (nodeps || !(d = opendir(sys)))
		return;
	while ((e = readdir(d)) && n < 256) {
		snprintf(path, sizeof path, "%s/%s/partition", sys, e->d_name);
		if (e->d_name[0] != '.' && access(path, F_OK) == 0)
			parts[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(parts, n, sizeof *parts, cmp);
	for (i = 0; i < n; i++) {
		snprintf(path, sizeof path, "%s/%s", sys, parts[i]);
		row(path, parts[i], i + 1 < n ? "├─" : "└─", "part");
		free(parts[i]);
	}
}

int main(int argc, char **argv)
{
	DIR *d;
	struct dirent *e;
	char *names[256];
	int c, n = 0, i;
	while ((c = getopt(argc, argv, "fbnpd")) != -1)
		switch (c) {
		case 'f': fs = 1; break;
		case 'b': bytes = 1; break;
		case 'n': noheading = 1; break;
		case 'p': paths = 1; break;
		case 'd': nodeps = 1; break;
		default:
			fprintf(stderr, "usage: lsblk [-f] [-b] [-n] [-p] [-d] [DISK...]\n");
			return 2;
		}
	load_mounts();
	if (!noheading)
		printf(fs ? "%-16s %-6s %-16s %-36s %s\n" : "%-16s %7s %2s %6s %2s %-4s %s\n", "NAME",
		       fs ? "FSTYPE" : "MAJ:MIN", fs ? "LABEL" : "RM", fs ? "UUID" : "SIZE", fs ? "MOUNTPOINTS" : "RO", "TYPE",
		       "MOUNTPOINTS");
	if (optind < argc) {
		for (i = optind; i < argc; i++) {
			const char *name = strncmp(argv[i], "/dev/", 5) ? argv[i] : argv[i] + 5;
			char sys[300];
			snprintf(sys, sizeof sys, "/sys/block/%s", name);
			if (access(sys, F_OK)) {
				fprintf(stderr, "lsblk: %s: not a disk\n", argv[i]);
				return 1;
			}
			disk(name);
		}
		return 0;
	}
	if (!(d = opendir("/sys/block"))) {
		perror("lsblk: /sys/block");
		return 1;
	}
	while ((e = readdir(d)) && n < 256) {
		char path[300], buf[32];
		snprintf(path, sizeof path, "/sys/block/%s/size", e->d_name);
		slurp(path, buf, sizeof buf);
		if (e->d_name[0] != '.' && strcmp(buf, "0") && strncmp(e->d_name, "ram", 3))
			names[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(names, n, sizeof *names, cmp);
	for (i = 0; i < n; i++)
		disk(names[i]);
	return 0;
}
