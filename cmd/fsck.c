#include <blkid.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int mounted(const char *dev)
{
	FILE *f = fopen("/proc/self/mountinfo", "r");
	char *line = NULL;
	size_t cap = 0;
	struct stat st;
	unsigned a, b;
	int found = 0;
	if (stat(dev, &st) || !f)
		return 0;
	while (!found && getline(&line, &cap, f) > 0) {
		char *save, *p = strtok_r(line, " ", &save), *end;
		for (int i = 0; i < 2 && p; i++)
			p = strtok_r(NULL, " ", &save);
		if (!p)
			continue;
		a = strtoul(p, &end, 10);
		b = *end == ':' ? strtoul(end + 1, NULL, 10) : 0;
		found = S_ISBLK(st.st_mode) && st.st_rdev == makedev(a, b);
	}
	free(line);
	fclose(f);
	return found;
}

int main(int argc, char **argv)
{
	char type[8], label[64], uuid[40], tool[32], **args = calloc(argc + 2, sizeof *args);
	const char *dev, *force = NULL;
	int n = 1, safe = 0;
	if (!args || argc < 2)
		goto usage;
	dev = argv[argc - 1];
	if (*dev == '-')
		goto usage;
	for (int i = 1; i < argc - 1; i++)
		if (!strcmp(argv[i], "-t") && i + 1 < argc - 1) {
			force = argv[++i];
		} else {
			safe |= !strcmp(argv[i], "-n");
			args[n++] = argv[i];
		}
	args[n++] = (char *)dev;
	if (access(dev, R_OK)) {
		fprintf(stderr, "fsck: %s: %s\n", dev, strerror(errno));
		return 8;
	}
	if (!force) {
		if (blk_probe(dev, type, label, uuid) || !*type) {
			fprintf(stderr, "fsck: %s: unknown file system (use -t TYPE)\n", dev);
			return 8;
		}
		force = type;
	}
	if (!safe && mounted(dev)) {
		fprintf(stderr, "fsck: %s is mounted: unmount it first, or only look with -n\n", dev);
		return 8;
	}
	if (strchr(force, '/') || snprintf(tool, sizeof tool, "fsck.%s", force) >= (int)sizeof tool)
		goto usage;
	args[0] = tool;
	execvp(tool, args);
	if (errno == ENOENT)
		fprintf(stderr, "fsck: %s is not installed. Get it with: bpk install %s\n", tool,
			!strncmp(force, "ext", 3) ? "e2fsprogs" : !strcmp(force, "vfat") ? "dosfstools" : "its package");
	else
		fprintf(stderr, "fsck: %s: %s\n", tool, strerror(errno));
	return 8;
usage:
	fprintf(stderr, "usage: fsck [-t TYPE] [-n] [OPTION...] DEVICE\n");
	return 16;
}
