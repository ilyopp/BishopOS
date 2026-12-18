#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>

#define NEWROOT "/newroot"
#define LIVE "/live"
#define RW "/rw"
#define INIT "/sbin/init"

static const struct timespec forever = { 3600, 0 };
static char init_path[256] = INIT;
static char *init_argv[] = { init_path, NULL };
static char *init_env[64];

static void hang(void)
{
	for (;;)
		nanosleep(&forever, NULL);
}

static long sys_num(const char *path)
{
	char buf[32];
	int fd = open(path, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, buf, sizeof buf - 1);
	if (fd >= 0)
		close(fd);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	return strtol(buf, NULL, 10);
}

static unsigned char *bgrt(long *w, long *h, long *bpp, long *stride)
{
	static unsigned char img[16 << 20];
	long n = 0, r, off;
	int fd = open("/sys/firmware/acpi/bgrt/image", O_RDONLY);
	if (fd < 0)
		return NULL;
	while (n < (long)sizeof img && (r = read(fd, img + n, sizeof img - n)) > 0)
		n += r;
	close(fd);
	if (n < 54 || img[0] != 'B' || img[1] != 'M')
		return NULL;
	off = img[10] | img[11] << 8 | (long)img[12] << 16 | (long)img[13] << 24;
	*w = img[18] | img[19] << 8 | (long)img[20] << 16;
	*h = img[22] | img[23] << 8 | (long)img[24] << 16;
	*bpp = img[28] / 8;
	*stride = (*w * *bpp + 3) & ~3L;
	if ((*bpp != 3 && *bpp != 4) || img[25] || img[21] || off + *stride * *h > n)
		return NULL;
	return img + off;
}

static void splash(void)
{
	static unsigned char logo[4 + 2 * 256 * 384], line[4 * 8192];
	unsigned int var[40], ll, px;
	unsigned char fix[80], *bm = NULL, *p;
	long xres, yres, w, h, lx, top, bx = -1, by = -1, bw = 0, bh = 0, bb = 0, bs = 0, x, y, z, g;
	int fd, lf = open("/logo", O_RDONLY);
	ssize_t n = lf < 0 ? -1 : read(lf, logo, sizeof logo);
	if (lf >= 0)
		close(lf);
	if (n < 4 || (w = logo[0] | logo[1] << 8) <= 0 || (h = logo[2] | logo[3] << 8) <= 0 || w > 256 || 4 + 2 * w * h > n)
		return;
	if ((fd = open("/dev/fb0", O_RDWR)) < 0)
		return;
	if (ioctl(fd, 0x4600, var) < 0 || ioctl(fd, 0x4602, fix) < 0 || var[6] != 32 || var[0] > 8192) {
		close(fd);
		return;
	}
	xres = var[0];
	yres = var[1];
	memcpy(&ll, fix + 48, 4);
	if (ll < 4 * xres) {
		close(fd);
		return;
	}
	z = yres >= 1800 ? 2 : 1;
	top = (yres - h * z) / 2;
	if (sys_num("/sys/firmware/acpi/bgrt/status") == 1 && (bm = bgrt(&bw, &bh, &bb, &bs))) {
		bx = sys_num("/sys/firmware/acpi/bgrt/xoffset");
		by = sys_num("/sys/firmware/acpi/bgrt/yoffset");
		if (bx < 0 || by < 0 || bx + bw > xres || by + bh > yres)
			bm = NULL;
		else if (by + bh + h * z <= yres)
			top = by + bh + (yres - by - bh - h * z) / 2;
	}
	lx = (xres - w * z) / 2;
	if (top < 0 || top + h * z > yres || w * z > xres) {
		close(fd);
		return;
	}
	for (y = 0; y < yres; y++) {
		memset(line, 0, 4 * xres);
		if (bm && y >= by && y < by + bh)
			for (x = 0; x < bw; x++) {
				p = bm + (bh - 1 - (y - by)) * bs + x * bb;
				px = (unsigned int)p[2] << var[8] | (unsigned int)p[1] << var[11] | (unsigned int)p[0] << var[14];
				memcpy(line + 4 * (bx + x), &px, 4);
			}
		if (y >= top && y < top + h * z)
			for (x = 0; x < w * z; x++) {
				p = logo + 4 + 2 * (((y - top) / z) * w + x / z);
				g = p[0] * p[1] / 255;
				px = (unsigned int)g << var[8] | (unsigned int)g << var[11] | (unsigned int)g << var[14];
				memcpy(line + 4 * (lx + x), &px, 4);
			}
		if (pwrite(fd, line, 4 * xres, y * (long)ll) < 0)
			break;
	}
	var[21] = 128;
	ioctl(fd, 0x4601, var);
	close(fd);
}

static void console(void)
{
	int fd = open("/dev/console", O_RDWR | O_NOCTTY);
	if (fd < 0)
		fd = open("/dev/null", O_RDWR);
	if (fd < 0)
		return;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2)
		close(fd);
}

static int read_cmdline(char *buf, size_t size)
{
	size_t len = 0;
	ssize_t n;
	int fd = open("/proc/cmdline", O_RDONLY);
	if (fd >= 0) {
		while (len < size - 1 && (n = read(fd, buf + len, size - 1 - len)) > 0)
			len += n;
		close(fd);
	}
	buf[len] = 0;
	return fd < 0 ? -1 : 0;
}

static int arg(const char *cmdline, const char *key, char *out, size_t size)
{
	size_t kl = strlen(key), n;
	const char *p = cmdline, *e;
	int found = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n')
			p++;
		e = p;
		while (*e && *e != ' ' && *e != '\t' && *e != '\n')
			e++;
		if (e - p == 2 && !strncmp(p, "--", 2))
			break;
		if ((size_t)(e - p) > kl && !strncmp(p, key, kl) && p[kl] == '=') {
			n = e - p - kl - 1;
			if (n >= size)
				return -1;
			memcpy(out, p + kl + 1, n);
			out[n] = 0;
			found = 1;
		} else if ((size_t)(e - p) == kl && !strncmp(p, key, kl)) {
			*out = 0;
			found = 1;
		}
		p = e;
	}
	return found;
}

static int flag(const char *cmdline, const char *key)
{
	char v[8];
	return arg(cmdline, key, v, sizeof v) == 1 && !*v;
}

static int resolve(const char *spec, char *dev, size_t size);
static int live;

static int mount_live(const char *dev)
{
	int e;
	mkdir(LIVE, 0755);
	mkdir(RW, 0755);
	if (mount(dev, LIVE, "iso9660", MS_RDONLY, NULL) < 0)
		return -1;
	if (mount("tmpfs", RW, "tmpfs", 0, "mode=755") < 0)
		goto fail;
	mkdir(RW "/upper", 0755);
	mkdir(RW "/work", 0755);
	if (mount("overlay", NEWROOT, "overlay", 0, "lowerdir=" LIVE ",upperdir=" RW "/upper,workdir=" RW "/work") == 0)
		return 0;
	e = errno;
	umount2(RW, 0);
	errno = e;
fail:
	e = errno;
	umount2(LIVE, 0);
	errno = e;
	return -1;
}

static int mount_root(const char *spec, char *dev, size_t size, const char *type, int flags, int wait_ms)
{
	struct timespec tick = { 0, 20000000 };
	int err = ENODEV;
	struct stat st;
	int scan = 0, by_id = !strncmp(spec, "LABEL=", 6) || !strncmp(spec, "UUID=", 5);
	for (;;) {
		if (by_id && scan++ % 10)
			err = ENOENT;
		else if (resolve(spec, dev, size) < 0)
			err = ENOENT;
		else if (stat(dev, &st) < 0)
			err = errno;
		else if (live ? mount_live(dev) == 0 : mount(dev, NEWROOT, type, flags, NULL) == 0)
			return 0;
		else
			err = errno;
		if (err != ENOENT && err != ENXIO && err != ENOTBLK)
			break;
		if (wait_ms >= 0 && (wait_ms -= 20) < 0)
			break;
		nanosleep(&tick, NULL);
	}
	errno = err;
	return -1;
}

static void wipe(const char *dir, unsigned long root_dev)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	struct stat st;
	char path[4096];
	if (!d)
		return;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (snprintf(path, sizeof path, "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name) >= (int)sizeof path)
			continue;
		if (lstat(path, &st) < 0 || st.st_dev != root_dev)
			continue;
		if (S_ISDIR(st.st_mode)) {
			wipe(path, root_dev);
			rmdir(path);
		} else {
			unlink(path);
		}
	}
	closedir(d);
}

static void setup_env(char **envp)
{
	static const char *const defaults[] = { "PATH=/bin:/sbin:/usr/bin:/var/lib/bpk/bin", "HOME=/root", "TERM=linux" };
	int n = 0, i, j, have;
	for (i = 0; i < 3; i++) {
		have = 0;
		for (j = 0; envp && envp[j]; j++)
			if (!strncmp(envp[j], defaults[i], strchr(defaults[i], '=') - defaults[i] + 1) &&
			    strcmp(envp[j], "HOME=/"))
				have = 1;
		if (!have)
			init_env[n++] = (char *)defaults[i];
	}
	for (j = 0; envp && envp[j] && n < 63; j++)
		if (strcmp(envp[j], "HOME=/"))
			init_env[n++] = envp[j];
	init_env[n] = NULL;
}

static int ext_id(const char *dev, char *label, char *uuid)
{
	unsigned char sb[256], vd[72];
	int fd = open(dev, O_RDONLY), i;
	ssize_t n = -1, m = -1;
	if (fd >= 0) {
		if (lseek(fd, 1024, SEEK_SET) == 1024)
			n = read(fd, sb, sizeof sb);
		if (lseek(fd, 32768, SEEK_SET) == 32768)
			m = read(fd, vd, sizeof vd);
		close(fd);
	}
	if (m == (ssize_t)sizeof vd && vd[0] == 1 && !memcmp(vd + 1, "CD001", 5)) {
		memcpy(label, vd + 40, 32);
		for (i = 32; i > 0 && label[i - 1] == ' '; i--)
			;
		label[i] = 0;
		*uuid = 0;
		return 1;
	}
	if (n < (ssize_t)sizeof sb || sb[0x38] != 0x53 || sb[0x39] != 0xef)
		return -1;
	memcpy(label, sb + 0x78, 16);
	label[16] = 0;
	for (i = 0; i < 16; i++)
		snprintf(uuid + i * 2 + (i >= 4) + (i >= 6) + (i >= 8) + (i >= 10), 3, "%02x", sb[0x68 + i]);
	uuid[8] = uuid[13] = uuid[18] = uuid[23] = '-';
	uuid[36] = 0;
	return 0;
}

static int same_uuid(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if ((*a | 32) != (*b | 32))
			return 0;
	return *a == *b;
}

static int resolve_one(const char *spec, char *dev, size_t size)
{
	DIR *d;
	struct dirent *e;
	char path[300], label[33], uuid[37];
	int bylabel = !strncmp(spec, "LABEL=", 6), byuuid = !strncmp(spec, "UUID=", 5), found = 0, r;
	if (!bylabel && !byuuid) {
		snprintf(dev, size, "%s", spec);
		return 0;
	}
	d = opendir("/sys/class/block");
	if (!d)
		return -1;
	while (!found && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "/dev/%s", e->d_name);
		if ((r = ext_id(path, label, uuid)) < 0)
			continue;
		if ((bylabel && !strcmp(label, spec + 6)) || (byuuid && same_uuid(uuid, spec + 5))) {
			snprintf(dev, size, "%s", path);
			live = r;
			found = 1;
		}
	}
	closedir(d);
	return found ? 0 : -1;
}

static int resolve(const char *spec, char *dev, size_t size)
{
	char one[80];
	const char *p = spec + 6, *c;
	size_t n;
	if (strncmp(spec, "LABEL=", 6) || !strchr(spec, ','))
		return resolve_one(spec, dev, size);
	for (;; p = c + 1) {
		c = strchr(p, ',');
		n = c ? (size_t)(c - p) : strlen(p);
		if (n < sizeof one - 6) {
			snprintf(one, sizeof one, "LABEL=%.*s", (int)n, p);
			if (resolve_one(one, dev, size) == 0)
				return 0;
		}
		if (!c)
			return -1;
	}
}

static void rescue(const char *why)
{
	dprintf(2, "init: %s\ninit: starting the rescue system from memory\n", why);
	execve(INIT, (char *[]){ "init", NULL }, init_env);
	dprintf(2, "init: %s: %s\n", INIT, strerror(errno));
	hang();
}

static void fatal(const char *what)
{
	dprintf(2, "init: %s: %s\ninit: the system cannot start\n", what, strerror(errno));
	hang();
}

static const char *const moves[] = { "/dev", "/proc", "/sys" };

static int check_newroot(char *msg, size_t size, const char *dev)
{
	struct stat st;
	char p[64];
	int i;
	char ip[300];
	snprintf(ip, sizeof ip, NEWROOT "%s", init_path);
	if (lstat(ip, &st) < 0 || (!S_ISLNK(st.st_mode) && (!S_ISREG(st.st_mode) || !(st.st_mode & 0111)))) {
		snprintf(msg, size, "%s has no executable %s", dev, init_path);
		return -1;
	}
	for (i = 0; i < 3; i++) {
		snprintf(p, sizeof p, NEWROOT "%s", moves[i]);
		if (stat(p, &st) < 0 || !S_ISDIR(st.st_mode)) {
			snprintf(msg, size, "%s has no %s directory", dev, moves[i]);
			return -1;
		}
	}
	return 0;
}

static int move_mounts(char *msg, size_t size)
{
	char target[64];
	int i, j, e;
	for (i = 0; i < 3; i++) {
		snprintf(target, sizeof target, NEWROOT "%s", moves[i]);
		if (mount(moves[i], target, NULL, MS_MOVE, NULL) < 0) {
			e = errno;
			for (j = i - 1; j >= 0; j--) {
				snprintf(target, sizeof target, NEWROOT "%s", moves[j]);
				mount(target, moves[j], NULL, MS_MOVE, NULL);
			}
			snprintf(msg, size, "cannot move %s: %s", moves[i], strerror(e));
			return -1;
		}
	}
	return 0;
}

int main(int argc, char **argv, char **envp)
{
	char cmdline[4096], root[256], dev[300], type[32], msg[700], num[16];
	int flags = MS_RDONLY, wait_ms = 5000, r;
	(void)argc;
	(void)argv;
	setup_env(envp);
	struct stat rootst;
	struct statfs fs;

	if (getpid() != 1 || statfs("/", &fs) < 0 ||
	    (fs.f_type != (long)RAMFS_MAGIC && fs.f_type != (long)TMPFS_MAGIC)) {
		dprintf(2, "init: must run as process 1 from the initramfs\n");
		return 1;
	}
	mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, NULL);
	console();
	if (mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) < 0)
		dprintf(2, "init: cannot mount /proc: %s\n", strerror(errno));
	mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	splash();

	if (read_cmdline(cmdline, sizeof cmdline) < 0)
		rescue("cannot read the kernel command line");
	if (flag(cmdline, "rescue"))
		rescue("rescue requested on the kernel command line");
	r = arg(cmdline, "root", root, sizeof root);
	if (r < 0)
		rescue("root= is too long");
	if (!r || !*root)
		rescue("no root= on the kernel command line");
	r = arg(cmdline, "rootfstype", type, sizeof type);
	if (r < 0)
		rescue("rootfstype= is too long");
	if (!r || !*type)
		snprintf(type, sizeof type, "ext4");
	if (flag(cmdline, "rw"))
		flags = 0;
	if (flag(cmdline, "ro"))
		flags = MS_RDONLY;
	if (flag(cmdline, "rootwait"))
		wait_ms = -1;
	else if (arg(cmdline, "rootwait", num, sizeof num) == 1) {
		char *end;
		long v = strtol(num, &end, 10);
		if (*end || end == num || v < 0 || v > 3600)
			rescue("rootwait= must be a number of seconds between 0 and 3600");
		wait_ms = (int)v * 1000;
	}
	r = arg(cmdline, "init", init_path, sizeof init_path);
	if (r < 0)
		rescue("init= is too long");
	if (!r || !*init_path)
		snprintf(init_path, sizeof init_path, INIT);
	else if (init_path[0] != '/')
		rescue("init= must be an absolute path");

	if (mkdir(NEWROOT, 0755) < 0 && errno != EEXIST)
		rescue("cannot create " NEWROOT);
	if (mount_root(root, dev, sizeof dev, type, flags, wait_ms) < 0) {
		if (errno == ENOENT || errno == ENXIO)
			snprintf(msg, sizeof msg, "root device %s not found", root);
		else
			snprintf(msg, sizeof msg, "cannot mount %s as %s: %s", root, type, strerror(errno));
		rescue(msg);
	}
	if (check_newroot(msg, sizeof msg, dev) < 0 || move_mounts(msg, sizeof msg) < 0) {
		umount2(NEWROOT, 0);
		rescue(msg);
	}
	if (stat("/", &rootst) < 0 || chdir(NEWROOT) < 0)
		fatal("cannot enter the new root");
	wipe("/", rootst.st_dev);
	if (mount(".", "/", NULL, MS_MOVE, NULL) < 0)
		fatal("cannot move the new root to /");
	if (chroot(".") < 0 || chdir("/") < 0)
		fatal("cannot change root");
	execve(init_path, init_argv, init_env);
	fatal("cannot start the init program");
	return 1;
}
