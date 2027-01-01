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
	static const char *const known[] = { "ext4", "iso9660", "vfat", "exfat", "ntfs3", "btrfs", "xfs", "udf", "f2fs", NULL };
	const char *dev = resolve(spec), *one[] = { type, NULL }, *const *t = type && strcmp(type, "auto") ? one : known;
	int err = 0;
	if (!dev) {
		dprintf(2, "mount: %s: no such disk\n", spec);
		return 1;
	}
	if (flags & (MS_BIND | MS_REMOUNT))
		t = one;
	do {
		if (mount(dev, dir, *t, flags | (t == one ? 0 : MS_SILENT), data && *data ? data : NULL) == 0)
			return 0;
		if (errno != EINVAL && errno != ENODEV)
			err = errno;
		if ((errno == EACCES || errno == EROFS) && !(flags & MS_RDONLY) &&
		    mount(dev, dir, *t, flags | MS_RDONLY, data && *data ? data : NULL) == 0) {
			dprintf(2, "mount: %s is mounted read only\n", dir);
			return 0;
		}
	} while (*t && *++t && err != EBUSY && err != ENOENT && err != EPERM && err != ENOTBLK);
	if (!err && t != one && t != one + 1)
		dprintf(2, "mount: %s: no file system Bishop knows\n", dev);
	else
		dprintf(2, "mount: %s: %s\n", err == ENOTBLK || err == EBUSY || (err == ENOENT && access(dev, F_OK) < 0) ? dev : dir, strerror(err ? err : errno));
	return 1;
}

static unsigned long options(char *list, char *data, size_t size)
{
	static const struct {
		const char *name;
		unsigned long flag;
	} names[] = {
		{ "ro", MS_RDONLY }, { "nosuid", MS_NOSUID }, { "nodev", MS_NODEV }, { "noexec", MS_NOEXEC },
		{ "noatime", MS_NOATIME }, { "nodiratime", MS_NODIRATIME }, { "relatime", MS_RELATIME }, { "sync", MS_SYNCHRONOUS },
		{ "bind", MS_BIND }, { "remount", MS_REMOUNT }, { "nofail", 0 }, { "suid", 0 }, { "exec", 0 }, { "dev", 0 },
		{ "auto", 0 }, { "noauto", 0 }, { "user", 0 }, { "nouser", 0 }, { "defaults", 0 }, { "rw", 0 },
	};
	unsigned long flags = 0;
	char *o, *save;
	size_t i;
	*data = 0;
	for (o = list ? strtok_r(list, ",", &save) : NULL; o; o = strtok_r(NULL, ",", &save)) {
		for (i = 0; i < sizeof names / sizeof *names && strcmp(o, names[i].name); i++)
			;
		if (i < sizeof names / sizeof *names)
			flags |= names[i].flag;
		else if (strncmp(o, "x-", 2) && strlen(data) + strlen(o) + 2 < size)
			snprintf(data + strlen(data), size - strlen(data), "%s%s", *data ? "," : "", o);
	}
	return flags;
}

static int listed(const char *list, const char *name)
{
	size_t n = strlen(name);
	const char *p = list;
	while (p && *p) {
		if (!strncmp(p, name, n) && (!p[n] || p[n] == ','))
			return 1;
		p = strchr(p, ',');
		p += p != NULL;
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
		char *w[4] = { 0 }, *p, data[512], *save;
		int n = 0;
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
		if (n < 3 || !strcmp(w[1], "/") || listed(w[3], "noauto") || mounted(w[1]))
			continue;
		{
			unsigned long flags = options(w[3], data, sizeof data);
			bad |= do_mount(w[0], w[1], w[2], flags, data);
		}
	}
	fclose(f);
	return bad;
}

int main(int argc, char **argv)
{
	const char *type = NULL;
	char data[512] = "";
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
			flags |= options(argv[++i], data, sizeof data);
		else if (!strcmp(argv[i], "-r"))
			flags |= MS_RDONLY;
		else
			break;
	}
	if (argc - i == 1 && flags & MS_REMOUNT)
		return do_mount("none", argv[i], NULL, flags, data);
	if (argc - i != 2) {
		dprintf(2, "usage: mount [-r] [-o options] [-t TYPE] SOURCE|UUID=..|LABEL=.. DIR\n"
			   "       mount -a                 mount what /etc/fstab lists\n");
		return 2;
	}
	return do_mount(argv[i], argv[i + 1], type, flags, data);
}
