#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>

static void put(const char *s)
{
	write(1, s, strlen(s));
}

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
	if (mount(type, target, type, flags, NULL) < 0) {
		put("init: montage impossible : ");
		put(target);
		put("\n");
	}
}

int main(void)
{
	mnt("devtmpfs", "/dev", MS_NOSUID);
	console();
	mnt("proc", "/proc", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	mnt("sysfs", "/sys", MS_NOSUID | MS_NODEV | MS_NOEXEC);
	sethostname("bishop", 6);

	put("\n  Bishop OS\n\n");

	sync();
	reboot(RB_AUTOBOOT);
	for (;;)
		;
}
