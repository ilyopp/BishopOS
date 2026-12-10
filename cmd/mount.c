#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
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

int main(int argc, char **argv)
{
	const char *type = NULL;
	unsigned long flags = 0;
	int i;

	if (argc == 1)
		return show();
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-t") && i + 1 < argc)
			type = argv[++i];
		else if (!strcmp(argv[i], "-r"))
			flags |= MS_RDONLY;
		else
			break;
	}
	if (!type || argc - i != 2) {
		dprintf(2, "usage: mount [-r] -t TYPE SOURCE DIR\n");
		return 2;
	}
	if (mount(argv[i], argv[i + 1], type, flags, NULL) < 0) {
		dprintf(2, "mount: %s: %s\n", argv[i + 1], strerror(errno));
		return 1;
	}
	return 0;
}
