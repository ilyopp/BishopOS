#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>

#define NEWROOT "/newroot"
#define INIT "/sbin/init"

static const struct timespec forever = { 3600, 0 };
static char *const init_argv[] = { "init", NULL };
static char *const init_env[] = { "PATH=/bin:/sbin", "HOME=/root", "TERM=linux", NULL };

static void hang(void)
{
	for (;;)
		nanosleep(&forever, NULL);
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

static int mount_root(const char *dev, const char *type, int flags, int wait_ms)
{
	struct timespec tick = { 0, 50000000 };
	int err = ENODEV;
	struct stat st;
	for (;;) {
		if (stat(dev, &st) < 0)
			err = errno;
		else if (mount(dev, NEWROOT, type, flags, NULL) == 0)
			return 0;
		else
			err = errno;
		if (err != ENOENT && err != ENXIO && err != ENOTBLK)
			break;
		if (wait_ms >= 0 && (wait_ms -= 50) < 0)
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

static void rescue(const char *why)
{
	dprintf(2, "init: %s\ninit: starting the rescue system from memory\n", why);
	execve(INIT, init_argv, init_env);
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
	if (stat(NEWROOT INIT, &st) < 0 || !S_ISREG(st.st_mode) || !(st.st_mode & 0111)) {
		snprintf(msg, size, "%s has no executable %s", dev, INIT);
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

int main(void)
{
	char cmdline[4096], root[256], type[32], msg[512];
	int flags = MS_RDONLY, wait_ms = 5000, r;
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

	if (mkdir(NEWROOT, 0755) < 0 && errno != EEXIST)
		rescue("cannot create " NEWROOT);
	if (mount_root(root, type, flags, wait_ms) < 0) {
		if (errno == ENOENT || errno == ENXIO)
			snprintf(msg, sizeof msg, "root device %s not found", root);
		else
			snprintf(msg, sizeof msg, "cannot mount %s as %s: %s", root, type, strerror(errno));
		rescue(msg);
	}
	if (check_newroot(msg, sizeof msg, root) < 0 || move_mounts(msg, sizeof msg) < 0) {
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
	execve(INIT, init_argv, init_env);
	fatal("cannot start " INIT);
	return 1;
}
