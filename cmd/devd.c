#include <blkid.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DB "/run/udev/data"
#define TAGS "/run/udev/tags"
#define NETLINK_UEVENT 15
#define GROUP_KERNEL 1
#define GROUP_UDEV 2

struct nl_addr {
	unsigned short family, pad;
	unsigned int pid, groups;
};

struct dev {
	char syspath[512], subsystem[64], devtype[64], devname[256], sysname[128], action[16], seqnum[32];
	int major, minor;
	char props[4096];
	size_t plen;
	char tags[256];
};

static int sock = -1;

static unsigned int murmur2(const char *s)
{
	const unsigned int m = 0x5bd1e995;
	size_t len = strlen(s);
	unsigned int h = (unsigned int)len;
	const unsigned char *d = (const unsigned char *)s;
	while (len >= 4) {
		unsigned int k = d[0] | d[1] << 8 | d[2] << 16 | (unsigned int)d[3] << 24;
		k *= m;
		k ^= k >> 24;
		k *= m;
		h *= m;
		h ^= k;
		d += 4;
		len -= 4;
	}
	if (len == 3)
		h ^= d[2] << 16;
	if (len >= 2)
		h ^= d[1] << 8;
	if (len >= 1) {
		h ^= d[0];
		h *= m;
	}
	h ^= h >> 13;
	h *= m;
	h ^= h >> 15;
	return h;
}

static unsigned int be32(unsigned int v)
{
	return (v >> 24) | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | v << 24;
}

static int read_file(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t r;
	if (fd < 0)
		return -1;
	r = read(fd, buf, n - 1);
	close(fd);
	if (r < 0)
		return -1;
	buf[r] = 0;
	return (int)r;
}

static void prop(struct dev *d, const char *key, const char *val)
{
	int n = snprintf(d->props + d->plen, sizeof d->props - d->plen, "%s=%s", key, val);
	if (n > 0 && (size_t)n < sizeof d->props - d->plen)
		d->plen += n + 1;
}

static void tag(struct dev *d, const char *t)
{
	size_t n = strlen(d->tags);
	snprintf(d->tags + n, sizeof d->tags - n, "%s:", t);
}

static int bits(const char *dir, const char *name, unsigned long *out, int words)
{
	char path[640], buf[1024], *p, *end;
	int n = 0, i;
	unsigned long tmp[64];
	memset(out, 0, words * sizeof *out);
	snprintf(path, sizeof path, "%s/capabilities/%s", dir, name);
	if (read_file(path, buf, sizeof buf) < 0)
		return 0;
	for (p = buf; n < 64; p = end) {
		unsigned long v = strtoul(p, &end, 16);
		if (end == p)
			break;
		tmp[n++] = v;
	}
	for (i = 0; i < n && i < words; i++)
		out[i] = tmp[n - 1 - i];
	return 1;
}

static int has(const unsigned long *b, int bit)
{
	return (b[bit / (8 * sizeof *b)] >> (bit % (8 * sizeof *b))) & 1;
}

static void input_props(struct dev *d)
{
	char dir[512];
	unsigned long ev[1], key[12], rel[1], abs[1], pr[1];
	struct stat st;
	int i, keys = 0, kbd = 1;
	snprintf(dir, sizeof dir, "%s/capabilities", d->syspath);
	if (stat(dir, &st) == 0)
		snprintf(dir, sizeof dir, "%s", d->syspath);
	else {
		char *slash;
		snprintf(dir, sizeof dir, "%s", d->syspath);
		if ((slash = strrchr(dir, '/')))
			*slash = 0;
	}
	if (!bits(dir, "ev", ev, 1))
		return;
	bits(dir, "key", key, 12);
	bits(dir, "rel", rel, 1);
	bits(dir, "abs", abs, 1);
	{
		char path[640], buf[64];
		snprintf(path, sizeof path, "%s/properties", dir);
		pr[0] = read_file(path, buf, sizeof buf) > 0 ? strtoul(buf, NULL, 16) : 0;
	}
	prop(d, "ID_INPUT", "1");
	for (i = 1; i < 256; i++)
		keys |= has(key, i);
	for (i = 1; i < 32; i++)
		kbd &= has(key, i);
	if (has(ev, 1) && keys)
		prop(d, "ID_INPUT_KEY", "1");
	if (has(ev, 1) && kbd)
		prop(d, "ID_INPUT_KEYBOARD", "1");
	if (has(ev, 2) && has(rel, 0) && has(rel, 1) && has(key, 0x110))
		prop(d, "ID_INPUT_MOUSE", "1");
	if (has(ev, 3) && has(abs, 0) && has(abs, 1)) {
		if (has(key, 0x140) || has(key, 0x14b))
			prop(d, "ID_INPUT_TABLET", "1");
		else if (has(key, 0x145) && !(pr[0] & 2))
			prop(d, "ID_INPUT_TOUCHPAD", "1");
		else if (has(key, 0x110))
			prop(d, "ID_INPUT_MOUSE", "1");
		else if (has(key, 0x14a) || (pr[0] & 2))
			prop(d, "ID_INPUT_TOUCHSCREEN", "1");
		else if (has(key, 0x120) || has(key, 0x130))
			prop(d, "ID_INPUT_JOYSTICK", "1");
	}
	if (has(ev, 5))
		prop(d, "ID_INPUT_SWITCH", "1");
}

static void share(const char *path, const char *group, int mode)
{
	struct group *g = getgrnam(group);
	if (chown(path, 0, g ? g->gr_gid : 0) == 0)
		chmod(path, g || (mode & 6) == 6 ? mode : 0600);
}

static const struct {
	const char *subsystem, *prefix, *group;
	int mode;
} nodes[] = {
	{ "sound", "snd/", "audio", 0660 }, { "drm", "dri/renderD", "video", 0666 }, { "drm", "dri/card", "video", 0660 },
	{ "video4linux", "video", "video", 0660 }, { "misc", "fuse", "root", 0666 }, { "misc", "kvm", "root", 0666 },
	{ "misc", "net/tun", "root", 0666 }, { "misc", "ntsync", "root", 0666 }, { "misc", "rfkill", "video", 0664 },
	{ "tty", "ttyUSB", "dialout", 0660 }, { "tty", "ttyACM", "dialout", 0660 }, { "usbmisc", "usb/lp", "lp", 0660 }
};

static void permissions(struct dev *d)
{
	char path[600];
	size_t i;
	if (!strcmp(d->subsystem, "backlight")) {
		snprintf(path, sizeof path, "%s/brightness", d->syspath);
		share(path, "video", 0664);
	}
	if (!*d->devname || strstr(d->devname, ".."))
		return;
	snprintf(path, sizeof path, "/dev/%s", d->devname);
	for (i = 0; i < sizeof nodes / sizeof *nodes; i++)
		if (!strcmp(d->subsystem, nodes[i].subsystem) && !strncmp(d->devname, nodes[i].prefix, strlen(nodes[i].prefix)))
			share(path, nodes[i].group, nodes[i].mode);
}

static void text_prop(struct dev *d, const char *key, const char *val, int encode)
{
	char out[600], *o = out;
	for (; *val && o < out + sizeof out - 5; val++) {
		unsigned char c = *val;
		int plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("#+-.:=@_", c);
		if (plain || (c >= 0x80 && !encode))
			*o++ = c;
		else if (encode)
			o += sprintf(o, "\\x%02x", c);
		else
			*o++ = '_';
	}
	*o = 0;
	if (*out)
		prop(d, key, out);
}

static int up_attr(const char *syspath, const char *marker, const char *name, char *buf, size_t size)
{
	char dir[512], path[640];
	snprintf(dir, sizeof dir, "%s", syspath);
	while (strlen(dir) > strlen("/sys/devices")) {
		snprintf(path, sizeof path, "%s/%s", dir, marker);
		if (access(path, F_OK) == 0) {
			size_t n;
			snprintf(path, sizeof path, "%s/%s", dir, name);
			if (read_file(path, buf, size) <= 0)
				return 0;
			for (n = strlen(buf); n && (buf[n - 1] == '\n' || buf[n - 1] == ' '); n--)
				buf[n - 1] = 0;
			return *buf != 0;
		}
		*strrchr(dir, '/') = 0;
	}
	return 0;
}

static void block_props(struct dev *d)
{
	char dev[300], type[8], label[64], uuid[40], v[256], serial[600] = "", model[256] = "";
	int usb;
	if (!strncmp(d->sysname, "sr", 2) || !strncmp(d->sysname, "ram", 3))
		return;
	usb = up_attr(d->syspath, "idVendor", "idVendor", v, sizeof v);
	if (usb)
		prop(d, "ID_BUS", "usb");
	if (up_attr(d->syspath, "device/vendor", "device/vendor", v, sizeof v) && strncmp(v, "0x", 2))
		text_prop(d, "ID_VENDOR", v, 0);
	if (up_attr(d->syspath, "device/model", "device/model", model, sizeof model))
		text_prop(d, "ID_MODEL", model, 0);
	if ((usb && up_attr(d->syspath, "idVendor", "serial", v, sizeof v)) ||
	    up_attr(d->syspath, "device/serial", "device/serial", v, sizeof v) || up_attr(d->syspath, "serial", "serial", v, sizeof v) ||
	    up_attr(d->syspath, "device/wwid", "device/wwid", v, sizeof v)) {
		text_prop(d, "ID_SERIAL_SHORT", v, 0);
		snprintf(serial, sizeof serial, "%s%s%s", model, *model ? "_" : "", v);
		text_prop(d, "ID_SERIAL", serial, 0);
	}
	snprintf(dev, sizeof dev, "/dev/%s", d->devname);
	if (blk_probe(dev, type, label, uuid) < 0)
		return;
	prop(d, "ID_FS_TYPE", !strcmp(type, "luks") ? "crypto_LUKS" : type);
	prop(d, "ID_FS_USAGE", !strcmp(type, "luks") ? "crypto" : !strcmp(type, "swap") ? "other" : "filesystem");
	text_prop(d, "ID_FS_UUID", uuid, 0);
	text_prop(d, "ID_FS_UUID_ENC", uuid, 1);
	text_prop(d, "ID_FS_LABEL", label, 0);
	text_prop(d, "ID_FS_LABEL_ENC", label, 1);
}

static int has_prop(const struct dev *d, const char *want)
{
	size_t i;
	for (i = 0; i < d->plen; i += strlen(d->props + i) + 1)
		if (!strcmp(d->props + i, want))
			return 1;
	return 0;
}

static void classify(struct dev *d)
{
	*d->tags = 0;
	permissions(d);
	if (!strcmp(d->subsystem, "input")) {
		input_props(d);
		if (!strncmp(d->sysname, "input", 5))
			tag(d, "seat");
		if (*d->devname) {
			char path[300];
			tag(d, "uaccess");
			if (has_prop(d, "ID_INPUT_SWITCH=1") || has_prop(d, "ID_INPUT_KEY=1"))
				tag(d, "power-switch");
			snprintf(path, sizeof path, "/dev/%s", d->devname);
			if (has_prop(d, "ID_INPUT_JOYSTICK=1") && !has_prop(d, "ID_INPUT_KEYBOARD=1") && !strstr(path, ".."))
				share(path, "video", 0660);
		}
	} else if (!strcmp(d->subsystem, "block") && *d->devname)
		block_props(d);
	else if (!strcmp(d->subsystem, "drm") && !strncmp(d->sysname, "card", 4) && !strchr(d->sysname, '-')) {
		tag(d, "seat");
		tag(d, "master-of-seat");
		tag(d, "uaccess");
	} else if (!strcmp(d->subsystem, "drm") && *d->devname)
		tag(d, "uaccess");
	else if (!strcmp(d->subsystem, "graphics") && !strcmp(d->sysname, "fb0")) {
		tag(d, "seat");
		tag(d, "master-of-seat");
	} else if (!strcmp(d->subsystem, "sound") && !strncmp(d->sysname, "card", 4)) {
		tag(d, "seat");
		prop(d, "SOUND_INITIALIZED", "1");
	}
	else if (!strcmp(d->subsystem, "sound") || !strcmp(d->subsystem, "video4linux") || !strcmp(d->subsystem, "hidraw"))
		tag(d, "uaccess");
	if (!strcmp(d->subsystem, "drm") && !strncmp(d->sysname, "card", 4) && !strchr(d->sysname, '-'))
		prop(d, "ID_FOR_SEAT", d->sysname);
}

static void db_id(const struct dev *d, char *id, size_t n)
{
	if (d->major || d->minor)
		snprintf(id, n, "%c%d:%d", !strcmp(d->subsystem, "block") ? 'b' : 'c', d->major, d->minor);
	else if (!strcmp(d->subsystem, "net")) {
		char path[640], buf[32];
		snprintf(path, sizeof path, "%s/ifindex", d->syspath);
		if (read_file(path, buf, sizeof buf) > 0)
			snprintf(id, n, "n%d", atoi(buf));
		else
			snprintf(id, n, "+net:%s", d->sysname);
	} else
		snprintf(id, n, "+%s:%s", d->subsystem, d->sysname);
}

static void store(struct dev *d, unsigned long long usec)
{
	char id[160], path[512], tmp[520], *t, *save, tags[256];
	FILE *f;
	size_t i;
	db_id(d, id, sizeof id);
	snprintf(path, sizeof path, DB "/%s", id);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fprintf(f, "I:%llu\n", usec);
	for (i = 0; i < d->plen; i += strlen(d->props + i) + 1)
		fprintf(f, "E:%s\n", d->props + i);
	snprintf(tags, sizeof tags, "%s", d->tags);
	for (t = strtok_r(tags, ":", &save); t; t = strtok_r(NULL, ":", &save)) {
		char tp[512];
		int fd;
		fprintf(f, "G:%s\nQ:%s\n", t, t);
		snprintf(tp, sizeof tp, TAGS "/%s", t);
		mkdir(tp, 0755);
		snprintf(tp, sizeof tp, TAGS "/%s/%s", t, id);
		if ((fd = open(tp, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) >= 0)
			close(fd);
	}
	fclose(f);
	rename(tmp, path);
}

static void forget(const struct dev *d)
{
	char id[160], path[512];
	DIR *td;
	struct dirent *e;
	db_id(d, id, sizeof id);
	snprintf(path, sizeof path, DB "/%s", id);
	unlink(path);
	if ((td = opendir(TAGS))) {
		while ((e = readdir(td))) {
			if (e->d_name[0] == '.')
				continue;
			snprintf(path, sizeof path, TAGS "/%s/%s", e->d_name, id);
			unlink(path);
		}
		closedir(td);
	}
}

static void announce(struct dev *d, unsigned long long usec)
{
	unsigned char msg[8192];
	unsigned int hdr[8];
	char num[32], *t, *save, tags[256];
	struct nl_addr to = { 16, 0, 0, GROUP_UDEV };
	unsigned long long bloom = 0;
	size_t len;
	if (sock < 0)
		return;
	snprintf(tags, sizeof tags, "%s", d->tags);
	for (t = strtok_r(tags, ":", &save); t; t = strtok_r(NULL, ":", &save)) {
		unsigned int h = murmur2(t);
		bloom |= 1ULL << (h & 63) | 1ULL << (h >> 6 & 63) | 1ULL << (h >> 12 & 63) | 1ULL << (h >> 18 & 63);
	}
	snprintf(num, sizeof num, "%llu", usec);
	prop(d, "USEC_INITIALIZED", num);
	if (*d->tags) {
		char tv[260];
		snprintf(tv, sizeof tv, ":%s", d->tags);
		prop(d, "TAGS", tv);
		prop(d, "CURRENT_TAGS", tv);
	}
	memcpy(msg, "libudev", 8);
	hdr[0] = be32(0xfeedcafe);
	hdr[1] = 40;
	hdr[2] = 40;
	hdr[3] = (unsigned int)d->plen;
	hdr[4] = be32(murmur2(d->subsystem));
	hdr[5] = *d->devtype ? be32(murmur2(d->devtype)) : 0;
	hdr[6] = be32((unsigned int)(bloom >> 32));
	hdr[7] = be32((unsigned int)bloom);
	memcpy(msg + 8, hdr, sizeof hdr);
	len = 40 + d->plen;
	if (len > sizeof msg)
		return;
	memcpy(msg + 40, d->props, d->plen);
	sendto(sock, msg, len, 0, (struct sockaddr *)&to, sizeof to);
}

static void base_props(struct dev *d)
{
	char v[512];
	d->plen = 0;
	prop(d, "ACTION", *d->action ? d->action : "add");
	prop(d, "DEVPATH", d->syspath + 4);
	prop(d, "SUBSYSTEM", d->subsystem);
	if (*d->devtype)
		prop(d, "DEVTYPE", d->devtype);
	if (*d->devname) {
		snprintf(v, sizeof v, "/dev/%s", d->devname);
		prop(d, "DEVNAME", v);
	}
	if (d->major || d->minor) {
		snprintf(v, sizeof v, "%d", d->major);
		prop(d, "MAJOR", v);
		snprintf(v, sizeof v, "%d", d->minor);
		prop(d, "MINOR", v);
	}
	prop(d, "SEQNUM", *d->seqnum ? d->seqnum : "0");
}

static void uevent_field(struct dev *d, const char *line)
{
	if (!strncmp(line, "SUBSYSTEM=", 10))
		snprintf(d->subsystem, sizeof d->subsystem, "%s", line + 10);
	else if (!strncmp(line, "DEVTYPE=", 8))
		snprintf(d->devtype, sizeof d->devtype, "%s", line + 8);
	else if (!strncmp(line, "DEVNAME=", 8))
		snprintf(d->devname, sizeof d->devname, "%s", line + 8);
	else if (!strncmp(line, "MAJOR=", 6))
		d->major = atoi(line + 6);
	else if (!strncmp(line, "MINOR=", 6))
		d->minor = atoi(line + 6);
	else if (!strncmp(line, "ACTION=", 7))
		snprintf(d->action, sizeof d->action, "%s", line + 7);
	else if (!strncmp(line, "SEQNUM=", 7))
		snprintf(d->seqnum, sizeof d->seqnum, "%s", line + 7);
}

static void extra_fields(struct dev *d, const char *buf, size_t n, char sep)
{
	size_t i = 0;
	while (i < n) {
		const char *line = buf + i, *end = memchr(line, sep, n - i);
		size_t len = end ? (size_t)(end - line) : n - i;
		char one[512];
		if (len && len < sizeof one) {
			memcpy(one, line, len);
			one[len] = 0;
			if (strncmp(one, "ACTION=", 7) && strncmp(one, "DEVPATH=", 8) && strncmp(one, "SUBSYSTEM=", 10) &&
			    strncmp(one, "DEVTYPE=", 8) && strncmp(one, "DEVNAME=", 8) && strncmp(one, "MAJOR=", 6) &&
			    strncmp(one, "MINOR=", 6) && strncmp(one, "SEQNUM=", 7) && strchr(one, '=')) {
				char *eq = strchr(one, '=');
				*eq = 0;
				prop(d, one, eq + 1);
			}
		}
		i += len + 1;
	}
}

static unsigned long long now_usec(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (unsigned long long)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static void handle(struct dev *d, const char *raw, size_t rawlen, char sep)
{
	unsigned long long usec = now_usec();
	char *slash = strrchr(d->syspath, '/');
	snprintf(d->sysname, sizeof d->sysname, "%s", slash ? slash + 1 : d->syspath);
	if (!*d->subsystem)
		return;
	base_props(d);
	extra_fields(d, raw, rawlen, sep);
	if (!strcmp(d->action, "remove")) {
		*d->tags = 0;
		forget(d);
	} else {
		classify(d);
		store(d, usec);
	}
	announce(d, usec);
}

static void coldplug(const char *dir, int depth)
{
	DIR *dp;
	struct dirent *e;
	char path[512], buf[4096];
	int n;
	if (depth > 12 || !(dp = opendir(dir)))
		return;
	snprintf(path, sizeof path, "%s/uevent", dir);
	if ((n = read_file(path, buf, sizeof buf)) >= 0) {
		struct dev d;
		char *line, *save;
		memset(&d, 0, sizeof d);
		snprintf(d.syspath, sizeof d.syspath, "%s", dir);
		snprintf(path, sizeof path, "%s/subsystem", dir);
		{
			char link[512];
			ssize_t l = readlink(path, link, sizeof link - 1);
			if (l > 0) {
				char *s;
				link[l] = 0;
				s = strrchr(link, '/');
				snprintf(d.subsystem, sizeof d.subsystem, "%s", s ? s + 1 : link);
			}
		}
		{
			char copy[4096];
			memcpy(copy, buf, n + 1);
			for (line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
				uevent_field(&d, line);
		}
		snprintf(d.action, sizeof d.action, "add");
		handle(&d, buf, n, '\n');
	}
	while ((e = readdir(dp))) {
		struct stat st;
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
			coldplug(path, depth + 1);
	}
	closedir(dp);
}

int main(int argc, char **argv)
{
	struct nl_addr me = { 16, 0, 0, GROUP_KERNEL };
	char buf[8192];
	int ksock;
	pid_t pid;
	if (argc != 1) {
		fprintf(stderr, "usage: devd\n");
		return 2;
	}
	(void)argv;
	if (geteuid()) {
		fprintf(stderr, "devd: run it as root\n");
		return 1;
	}
	mkdir("/run/udev", 0755);
	mkdir(DB, 0755);
	mkdir(TAGS, 0755);
	if ((ksock = socket(16, SOCK_RAW | SOCK_CLOEXEC, NETLINK_UEVENT)) < 0 || bind(ksock, (struct sockaddr *)&me, sizeof me) < 0) {
		fprintf(stderr, "devd: cannot listen to the kernel: %s\n", strerror(errno));
		return 1;
	}
	sock = socket(16, SOCK_RAW | SOCK_CLOEXEC, NETLINK_UEVENT);
	if (sock >= 0) {
		struct nl_addr any = { 16, 0, 0, 0 };
		int ready = open("/run/udev/control", O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
		bind(sock, (struct sockaddr *)&any, sizeof any);
		if (ready >= 0)
			close(ready);
	}
	share("/sys/power/state", "video", 0664);
	coldplug("/sys/devices", 0);
	if ((pid = fork()) < 0)
		return 1;
	if (pid)
		return 0;
	setsid();
	for (;;) {
		ssize_t n = recv(ksock, buf, sizeof buf - 1, 0);
		struct dev d;
		size_t i;
		char *at;
		if (n <= 0)
			continue;
		buf[n] = 0;
		if (!(at = strchr(buf, '@')) || !strncmp(buf, "libudev", 7))
			continue;
		memset(&d, 0, sizeof d);
		snprintf(d.syspath, sizeof d.syspath, "/sys%s", at + 1);
		for (i = strlen(buf) + 1; i < (size_t)n; i += strlen(buf + i) + 1)
			uevent_field(&d, buf + i);
		handle(&d, buf + strlen(buf) + 1, n - strlen(buf) - 1, 0);
	}
}
