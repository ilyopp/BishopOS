#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define SHELL "/bin/bsh"

static char *const shell_argv[] = { "bsh", NULL };
static char *const shell_env[] = { "PATH=/bin", "HOME=/", "TERM=linux", NULL };

static void console(void)
{
	int fd = open("/dev/console", O_RDWR | O_NOCTTY);
	if (fd < 0)
		return;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2)
		close(fd);
}

static void mnt(const char *type, const char *target, unsigned long flags)
{
	struct stat root, t;
	if (stat("/", &root) == 0 && stat(target, &t) == 0 && root.st_dev != t.st_dev)
		return;
	if (mount(type, target, type, flags, NULL) < 0)
		dprintf(2, "init: cannot mount %s: %s\n", target, strerror(errno));
}

static void console_path(char *buf, size_t size)
{
	char active[128], *name;
	ssize_t n = -1;
	int fd = open("/sys/class/tty/console/active", O_RDONLY);

	if (fd >= 0) {
		n = read(fd, active, sizeof active - 1);
		close(fd);
	}
	if (n <= 0) {
		snprintf(buf, size, "/dev/console");
		return;
	}
	active[n] = 0;
	while (n > 0 && (active[n - 1] == '\n' || active[n - 1] == ' '))
		active[--n] = 0;
	name = strrchr(active, ' ');
	snprintf(buf, size, "/dev/%s", name ? name + 1 : active);
}

static pid_t spawn(const char *tty)
{
	pid_t pid = fork();
	int fd;

	if (pid != 0)
		return pid;
	setsid();
	fd = open(tty, O_RDWR);
	if (fd >= 0) {
		ioctl(fd, TIOCSCTTY, 0);
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
	execve(SHELL, shell_argv, shell_env);
	dprintf(2, "init: %s: %s\n", SHELL, strerror(errno));
	_exit(127);
}

int main(void)
{
	struct stat st;
	char tty[64];
	struct timespec start, end, delay = { 1, 0 };
	pid_t shell, pid;
	int status;
	setvbuf(stdout, NULL, _IONBF, 0);

	mnt("devtmpfs", "/dev", MS_NOSUID);
	console();
	mnt("proc", "/proc", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	mnt("sysfs", "/sys", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	mnt("tmpfs", "/tmp", MS_NOSUID | MS_NODEV);
	sethostname("bishop", 6);
	console_path(tty, sizeof tty);

	printf("\n  Bishop OS\n\n");

	if (stat(SHELL, &st) < 0) {
		dprintf(2, "init: %s: %s\n", SHELL, strerror(errno));
	} else {
		for (;;) {
			clock_gettime(CLOCK_MONOTONIC, &start);
			shell = spawn(tty);
			if (shell < 0) {
				dprintf(2, "init: fork: %s\n", strerror(errno));
				break;
			}
			do
				pid = waitpid(-1, &status, 0);
			while (pid != shell && !(pid < 0 && errno == ECHILD));
			clock_gettime(CLOCK_MONOTONIC, &end);
			if (end.tv_sec - start.tv_sec < 1)
				nanosleep(&delay, NULL);
		}
	}
	sync();
	reboot(RB_POWER_OFF);
	for (;;)
		;
}
