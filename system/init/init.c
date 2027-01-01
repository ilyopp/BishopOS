#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "early.h"

#define SHELL "/bin/bsh"
#define LOGIN "/bin/login"
#define RCLOG "/run/rc.log"

static char *const shell_argv[] = { "bsh", NULL };
static char *const login_argv[] = { "login", NULL };
static char *shell_env[64];
static volatile sig_atomic_t request;
static const struct timespec forever = { 3600, 0 };

static int mounted(const char *target)
{
	char up[64];
	struct stat above, t;
	snprintf(up, sizeof up, "%s/..", target);
	return stat(up, &above) == 0 && stat(target, &t) == 0 && above.st_dev != t.st_dev;
}

static void mnt(const char *type, const char *target, unsigned long flags)
{
	if (mounted(target))
		return;
	if (mount(type, target, type, flags, NULL) < 0)
		dprintf(2, "init: cannot mount %s: %s\n", target, strerror(errno));
}

static int wants_ro(void)
{
	char buf[4096];
	ssize_t n = -1;
	const char *p = buf, *e;
	int fd = open("/proc/cmdline", O_RDONLY), ro = 0;
	if (fd >= 0) {
		n = read(fd, buf, sizeof buf - 1);
		close(fd);
	}
	buf[n > 0 ? n : 0] = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n')
			p++;
		e = p;
		while (*e && *e != ' ' && *e != '\t' && *e != '\n')
			e++;
		if (e - p == 2 && !strncmp(p, "--", 2))
			break;
		if (e - p == 2 && (!strncmp(p, "ro", 2) || !strncmp(p, "rw", 2)))
			ro = p[1] == 'o';
		p = e;
	}
	return ro;
}

static void root_rw(void)
{
	if (wants_ro())
		return;
	if (mount(NULL, "/", NULL, MS_REMOUNT, NULL) < 0 && errno != EINVAL)
		dprintf(2, "init: cannot remount / read-write: %s\n", strerror(errno));
}

#define MAXCON 4

struct session {
	char tty[64];
	pid_t pid;
	int wait_ms;
	struct timespec since;
};

static struct session sessions[MAXCON];
static int nsessions;

static void put_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t r = write(fd, s, strlen(s));
		(void)r;
		close(fd);
	}
}

static void reprobe(const char *bus, int pci)
{
	char path[320], drv[256], cls[16];
	struct dirent *e;
	DIR *d;
	snprintf(path, sizeof path, "/sys/bus/%s/devices", bus);
	if (!(d = opendir(path)))
		return;
	while ((e = readdir(d))) {
		ssize_t n;
		int fd;
		if (e->d_name[0] == '.' || (!pci && !strchr(e->d_name, ':')))
			continue;
		if (pci) {
			snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/class", e->d_name);
			if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
				continue;
			n = read(fd, cls, sizeof cls - 1);
			close(fd);
			if (n < 6 || (strncmp(cls, "0x0280", 6) && strncmp(cls, "0x0d11", 6) && strncmp(cls, "0x03", 4)))
				continue;
			snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/net", e->d_name);
			if (!strncmp(cls, "0x0280", 6) && access(path, F_OK) == 0)
				continue;
			snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/driver", e->d_name);
			if (!strncmp(cls, "0x03", 4) && access(path, F_OK) == 0)
				continue;
		}
		snprintf(path, sizeof path, "/sys/bus/%s/devices/%s/driver", bus, e->d_name);
		n = readlink(path, drv, sizeof drv - 1);
		if (n > 0) {
			drv[n] = 0;
			if (!strrchr(drv, '/') || (!pci && strcmp(strrchr(drv, '/') + 1, "btusb")))
				continue;
			snprintf(path, sizeof path, "/sys/bus/%s/drivers/%s/unbind", bus, strrchr(drv, '/') + 1);
			put_str(path, e->d_name);
			snprintf(path, sizeof path, "/sys/bus/%s/drivers/%s/bind", bus, strrchr(drv, '/') + 1);
			put_str(path, e->d_name);
		} else {
			snprintf(path, sizeof path, "/sys/bus/%s/drivers_probe", bus);
			put_str(path, e->d_name);
		}
	}
	closedir(d);
}

static void show_rc_log(void)
{
	char buf[4096];
	ssize_t n;
	int fd = open(RCLOG, O_RDONLY | O_CLOEXEC);
	printf("\033[H\033[2J\n  Bishop OS\n\n");
	fflush(stdout);
	while (fd >= 0 && (n = read(fd, buf, sizeof buf)) > 0)
		write(1, buf, n);
	if (fd >= 0)
		close(fd);
}

static pid_t spawn(const char *tty, const char *path, char *const *argv)
{
	pid_t pid = fork();
	sigset_t none;
	int fd;
	if (pid != 0)
		return pid;
	setsid();
	signal(SIGTERM, SIG_DFL);
	signal(SIGUSR1, SIG_DFL);
	signal(SIGUSR2, SIG_DFL);
	signal(SIGINT, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	signal(SIGCHLD, SIG_DFL);
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	fd = open(tty, O_RDWR);
	if (fd >= 0) {
		ioctl(fd, TIOCSCTTY, 0);
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	} else if (strcmp(tty, "/dev/console"))
		_exit(1);
	execve(path, argv, shell_env);
	dprintf(2, "init: %s: %s\n", path, strerror(errno));
	_exit(127);
}

static void on_signal(int sig)
{
	if (sig == SIGHUP) {
		if (!request)
			request = SIGHUP;
		return;
	}
	request = sig == SIGINT ? SIGTERM : sig;
}

static void on_child(int sig)
{
	(void)sig;
}

static void reap_all(int ms)
{
	struct timespec tick = { 0, 20000000 };
	pid_t r;
	for (; ms > 0; ms -= 20) {
		while ((r = waitpid(-1, NULL, WNOHANG)) > 0)
			;
		if (r < 0 && errno == ECHILD)
			return;
		nanosleep(&tick, NULL);
	}
}

static void unescape(char *s)
{
	char *o = s;
	for (; *s; s++) {
		if (*s == '\\' && s[1] >= '0' && s[1] <= '7' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
			*o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
			s += 3;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
}

static int skip_mount(const char *dir)
{
	static const char *const keep[] = { "/", "/dev", "/proc", "/sys" };
	size_t i, n;
	for (i = 0; i < 4; i++) {
		n = strlen(keep[i]);
		if (!strcmp(dir, keep[i]) || (i && !strncmp(dir, keep[i], n) && dir[n] == '/'))
			return 1;
	}
	return 0;
}

static void unmount_all(void)
{
	static char buf[65536];
	static char *dirs[2048];
	size_t len = 0;
	ssize_t r;
	char *p, *e, *d;
	int fd = open("/proc/mounts", O_RDONLY), n = 0, i;
	if (fd < 0)
		return;
	while (len < sizeof buf - 1 && (r = read(fd, buf + len, sizeof buf - 1 - len)) > 0)
		len += r;
	close(fd);
	buf[len] = 0;
	for (p = buf; *p && n < 2048; p = e + 1) {
		e = strchr(p, '\n');
		if (!e)
			break;
		*e = 0;
		d = strchr(p, ' ');
		if (!d)
			continue;
		d++;
		if (strchr(d, ' '))
			*strchr(d, ' ') = 0;
		unescape(d);
		dirs[n++] = d;
	}
	for (i = n - 1; i >= 0; i--) {
		if (skip_mount(dirs[i]))
			continue;
		if (umount2(dirs[i], 0) < 0)
			umount2(dirs[i], MNT_DETACH);
	}
}

static void shutdown_system(int sig)
{
	unsigned int cmd = sig == SIGTERM ? RB_AUTOBOOT : sig == SIGUSR1 ? RB_HALT_SYSTEM : RB_POWER_OFF;
	printf("\ninit: stopping all processes\n");
	kill(-1, SIGTERM);
	kill(-1, SIGHUP);
	kill(-1, SIGCONT);
	reap_all(2000);
	kill(-1, SIGKILL);
	reap_all(1000);
	sync();
	unmount_all();
	if (mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL) < 0 && errno != EINVAL)
		dprintf(2, "init: cannot remount / read-only: %s\n", strerror(errno));
	sync();
	printf("init: %s\n", cmd == RB_AUTOBOOT ? "rebooting" : cmd == RB_HALT_SYSTEM ? "halted" : "powering off");
	reboot((int)cmd);
	for (;;)
		nanosleep(&forever, NULL);
}

static void add_session(const char *tty)
{
	struct session *s = &sessions[nsessions++];
	snprintf(s->tty, sizeof s->tty, "/dev/%s", tty);
	s->pid = -1;
}

static void find_consoles(void)
{
	char active[256], *name, *save;
	ssize_t n = -1;
	int fd = open("/sys/class/tty/console/active", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, active, sizeof active - 1);
		close(fd);
	}
	active[n > 0 ? n : 0] = 0;
	for (name = strtok_r(active, " \n", &save); name && nsessions < MAXCON; name = strtok_r(NULL, " \n", &save))
		add_session(name);
	if (!nsessions)
		add_session("console");
}

static int ms_since(const struct timespec *t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - t->tv_sec) * 1000 + (now.tv_nsec - t->tv_nsec) / 1000000;
}

static void catch_signals(void)
{
	static const int asked[] = { SIGTERM, SIGUSR1, SIGUSR2, SIGINT, SIGHUP };
	struct sigaction sa;
	sigset_t block;
	size_t i;
	sigemptyset(&block);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	for (i = 0; i < sizeof asked / sizeof *asked; i++)
		sigaddset(&block, asked[i]);
	sigaddset(&block, SIGCHLD);
	sigprocmask(SIG_BLOCK, &block, NULL);
	for (i = 0; i < sizeof asked / sizeof *asked; i++)
		sigaction(asked[i], &sa, NULL);
	sa.sa_handler = on_child;
	sigaction(SIGCHLD, &sa, NULL);
}

static void wait_signal(int ms)
{
	struct timespec pause_for = { 0, ms * 1000000L };
	sigset_t none, old;
	sigemptyset(&none);
	if (!ms) {
		sigsuspend(&none);
		return;
	}
	sigprocmask(SIG_SETMASK, &none, &old);
	nanosleep(&pause_for, NULL);
	sigprocmask(SIG_SETMASK, &old, NULL);
}

static void fill_dev(void)
{
	mnt("devtmpfs", "/dev", MS_NOSUID);
	symlink("/proc/self/fd", "/dev/fd");
	symlink("/proc/self/fd/0", "/dev/stdin");
	symlink("/proc/self/fd/1", "/dev/stdout");
	symlink("/proc/self/fd/2", "/dev/stderr");
	console();
	mkdir("/dev/pts", 0755);
	if (mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "mode=620,ptmxmode=666") < 0 && errno != EBUSY)
		dprintf(2, "init: cannot mount /dev/pts: %s\n", strerror(errno));
	mkdir("/dev/shm", 01777);
	mnt("tmpfs", "/dev/shm", MS_NOSUID | MS_NODEV);
}

static void fill_run(void)
{
	mkdir("/run", 0755);
	mnt("tmpfs", "/run", MS_NOSUID | MS_NODEV);
	chmod("/run", 0755);
	mount(NULL, "/run", NULL, MS_SHARED, NULL);
	mkdir("/run/host", 0755);
	if (mount("tmpfs", "/run/host", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=64k") == 0)
		mount(NULL, "/run/host", NULL, MS_PRIVATE, NULL);
	mkdir("/run/user", 0755);
}

static void mount_system(void)
{
	fill_dev();
	mnt("proc", "/proc", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	mnt("sysfs", "/sys", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	if (access("/sys/fs/cgroup", F_OK) == 0)
		mnt("cgroup2", "/sys/fs/cgroup", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	root_rw();
	if (access("/lib/firmware", F_OK) == 0 && fork() == 0) {
		reprobe("pci", 1);
		reprobe("usb", 0);
		_exit(0);
	}
	mnt("tmpfs", "/tmp", MS_NOSUID | MS_NODEV);
	if (access("/sys/firmware/efi/efivars", F_OK) == 0)
		mount("efivarfs", "/sys/firmware/efi/efivars", "efivarfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	fill_run();
}

static void run_rc(void)
{
	static char *const logged[] = { "bsh", "-c", "exec >> " RCLOG " 2>&1; . /etc/rc", NULL };
	static char *const plain[] = { "bsh", "/etc/rc", NULL };
	struct timespec tick = { 0, 50000000 };
	int log, left = 600;
	pid_t rc;
	if (access("/etc/rc", R_OK) < 0)
		return;
	log = open(RCLOG, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	rc = spawn(sessions[nsessions - 1].tty, SHELL, log >= 0 ? logged : plain);
	while (rc > 0 && left-- > 0 && waitpid(rc, NULL, WNOHANG) == 0)
		nanosleep(&tick, NULL);
	if (left < 0)
		dprintf(log >= 0 ? log : 2, "init: /etc/rc still running after 30 seconds, starting the shell\n");
	if (log >= 0)
		close(log);
}

static void reexec(char **envp)
{
	char pids[24 * MAXCON] = "";
	char *argv[] = { "init", "--reexec", pids, NULL };
	int i;
	for (i = 0; i < nsessions; i++)
		snprintf(pids + strlen(pids), sizeof pids - strlen(pids), "%s%d", i ? "," : "", (int)sessions[i].pid);
	execve("/sbin/init", argv, envp);
	dprintf(2, "init: cannot restart /sbin/init: %s\n", strerror(errno));
}

static void adopt_sessions(const char *pids)
{
	int i;
	for (i = 0; i < nsessions && *pids; i++) {
		pid_t pid = atoi(pids);
		sessions[i].pid = pid > 0 ? pid : -1;
		pids += strcspn(pids, ",");
		pids += *pids == ',';
	}
}

static void reap_sessions(void)
{
	pid_t pid;
	int i;
	while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
		for (i = 0; i < nsessions; i++) {
			struct session *s = &sessions[i];
			if (pid != s->pid)
				continue;
			s->pid = -1;
			s->wait_ms = ms_since(&s->since) < 1000 ? 1000 : 0;
			clock_gettime(CLOCK_MONOTONIC, &s->since);
		}
}

static void start_session(struct session *s)
{
	static int warned;
	struct stat st;
	if (stat(SHELL, &st) < 0) {
		if (!warned++)
			dprintf(2, "init: %s: %s\n", SHELL, strerror(errno));
	} else {
		s->pid = access(LOGIN, X_OK) ? spawn(s->tty, SHELL, shell_argv) : spawn(s->tty, LOGIN, login_argv);
		if (s->pid < 0)
			dprintf(2, "init: fork: %s\n", strerror(errno));
	}
	clock_gettime(CLOCK_MONOTONIC, &s->since);
	s->wait_ms = s->pid < 0 ? 1000 : 0;
}

static int start_sessions(void)
{
	int i, waiting = 0;
	for (i = 0; i < nsessions; i++) {
		struct session *s = &sessions[i];
		if (s->pid < 0 && (!s->wait_ms || ms_since(&s->since) >= s->wait_ms))
			start_session(s);
		waiting |= s->pid < 0;
	}
	return waiting;
}

int main(int argc, char **argv, char **envp)
{
	const char *host = getenv("hostname");
	int again = argc == 3 && !strcmp(argv[1], "--reexec");
	if (getpid() != 1) {
		dprintf(2, "init: must run as process 1\n");
		return 1;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	catch_signals();
	reboot(RB_DISABLE_CAD);
	find_consoles();
	build_env(shell_env, envp, "hostname=");
	if (again) {
		adopt_sessions(argv[2]);
	} else {
		mount_system();
		if (host && *host)
			sethostname(host, strlen(host));
		run_rc();
		show_rc_log();
	}
	for (;;) {
		if (request == SIGHUP) {
			request = 0;
			reexec(envp);
		}
		if (request)
			shutdown_system(request);
		reap_sessions();
		wait_signal(start_sessions() ? 100 : 0);
	}
}
