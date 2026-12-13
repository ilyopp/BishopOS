#include <blkid.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mount.h>

static int show(void)
{
	char buf[4096];
	ssize_t n;
	int fd = open("/proc/mounts", O_RDONLY);
	if (fd < 0) {
		dprintf(2, "mount: /proc/mounts: %s\n", strerror(errno));
		return 1;
	}
	while ((n = read(fd, buf, sizeof buf)) > 0)
		write(1, buf, n);
	close(fd);
	return 0;
}

static const char *resolve(const char *spec)
{
	static char dev[300];
	int bylabel = !strncmp(spec, "LABEL=", 6), byuuid = !strncmp(spec, "UUID=", 5);
	DIR *d;
	struct dirent *e;
	if (!bylabel && !byuuid)
		return spec;
	if (!(d = opendir("/sys/class/block")))
		return NULL;
	while ((e = readdir(d))) {
		char label[64], uuid[40], type[8];
		if (e->d_name[0] == '.')
			continue;
		snprintf(dev, sizeof dev, "/dev/%s", e->d_name);
		if (blk_probe(dev, type, label, uuid) < 0)
			continue;
		if ((bylabel && !strcmp(label, spec + 6)) || (byuuid && !strcasecmp(uuid, spec + 5))) {
			closedir(d);
			return dev;
		}
	}
	closedir(d);
	return NULL;
}

static int do_mount(const char *spec, const char *dir, const char *type, unsigned long flags, const char *data)
{
	const char *dev = resolve(spec);
	if (!dev) {
		dprintf(2, "mount: %s: no such disk\n", spec);
		return 1;
	}
	if (mount(dev, dir, type, flags, data && *data ? data : NULL) < 0) {
		dprintf(2, "mount: %s: %s\n", dir, strerror(errno));
		return 1;
	}
	return 0;
}

static int mounted(const char *dir)
{
	FILE *f = fopen("/proc/mounts", "r");
	char line[1024], a[512], b[512];
	int yes = 0;
	while (f && !yes && fgets(line, sizeof line, f)) {
		char *s = strchr(line, ' '), *t;
		if (!s || !(t = strchr(s + 1, ' ')))
			continue;
		snprintf(a, sizeof a, "%.*s", (int)(t - s - 1), s + 1);
		snprintf(b, sizeof b, "%s", dir);
		while (strlen(b) > 1 && b[strlen(b) - 1] == '/')
			b[strlen(b) - 1] = 0;
		for (s = a; (s = strstr(s, "\\040"));)
			memmove(s + 1, s + 4, strlen(s + 4) + 1), *s = ' ';
		yes = !strcmp(a, b);
	}
	if (f)
		fclose(f);
	return yes;
}

static int all(void)
{
	FILE *f = fopen("/etc/fstab", "r");
	char line[1024];
	int bad = 0;
	if (!f)
		return 0;
	while (fgets(line, sizeof line, f)) {
		char *w[4] = { 0 }, *p, data[512] = "", *o, *save;
		unsigned long flags = 0;
		int n = 0, skip = 0;
		line[strcspn(line, "#\n")] = 0;
		for (p = strtok_r(line, " \t", &save); p && n < 4; p = strtok_r(NULL, " \t", &save))
			w[n++] = p;
		if (n >= 3 && !strcmp(w[2], "swap")) {
			const char *dev = resolve(w[0]);
			if (!dev || (syscall(167, dev, 0) < 0 && errno != EBUSY)) {
				dprintf(2, "mount: swap %s: %s\n", w[0], dev ? strerror(errno) : "no such disk");
				bad = 1;
			}
			continue;
		}
		if (n < 3 || !strcmp(w[1], "/") || mounted(w[1]))
			continue;
		for (o = n > 3 ? strtok_r(w[3], ",", &save) : NULL; o; o = strtok_r(NULL, ",", &save))
			if (!strcmp(o, "noauto"))
				skip = 1;
			else if (!strcmp(o, "ro"))
				flags |= MS_RDONLY;
			else if (!strcmp(o, "nosuid"))
				flags |= MS_NOSUID;
			else if (!strcmp(o, "nodev"))
				flags |= MS_NODEV;
			else if (!strcmp(o, "noexec"))
				flags |= MS_NOEXEC;
			else if (!strcmp(o, "noatime"))
				flags |= MS_NOATIME;
			else if (!strcmp(o, "nodiratime"))
				flags |= MS_NODIRATIME;
			else if (!strcmp(o, "relatime"))
				flags |= MS_RELATIME;
			else if (!strcmp(o, "sync"))
				flags |= MS_SYNCHRONOUS;
			else if (!strcmp(o, "nofail") || !strncmp(o, "x-", 2) || !strcmp(o, "suid") || !strcmp(o, "exec") ||
				 !strcmp(o, "dev") || !strcmp(o, "auto") || !strcmp(o, "user") || !strcmp(o, "nouser"))
				;
			else if (strcmp(o, "defaults") && strcmp(o, "rw") && strlen(data) + strlen(o) + 2 < sizeof data)
				snprintf(data + strlen(data), sizeof data - strlen(data), "%s%s", *data ? "," : "", o);
		if (skip)
			;
		else if (!strcmp(w[2], "auto"))
			bad |= do_mount(w[0], w[1], "ext4", flags | MS_SILENT, data) &&
			       do_mount(w[0], w[1], "vfat", flags, data);
		else
			bad |= do_mount(w[0], w[1], w[2], flags, data);
	}
	fclose(f);
	return bad;
}

int main(int argc, char **argv)
{
	const char *type = NULL, *data = NULL;
	unsigned long flags = 0;
	int i;

	if (argc == 1)
		return show();
	if (argc == 2 && !strcmp(argv[1], "-a"))
		return all();
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-t") && i + 1 < argc)
			type = argv[++i];
		else if (!strcmp(argv[i], "-o") && i + 1 < argc)
			data = argv[++i];
		else if (!strcmp(argv[i], "-r"))
			flags |= MS_RDONLY;
		else
			break;
	}
	if (!type || argc - i != 2) {
		dprintf(2, "usage: mount [-r] [-o options] -t TYPE SOURCE|UUID=..|LABEL=.. DIR\n"
			   "       mount -a                 mount what /etc/fstab lists\n");
		return 2;
	}
	return do_mount(argv[i], argv[i + 1], type, flags, data);
}
