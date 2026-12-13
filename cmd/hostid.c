#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
	unsigned id = 0;
	char host[256];
	int fd = open("/etc/hostid", O_RDONLY | O_CLOEXEC);
	if (fd >= 0 && read(fd, &id, sizeof id) == (ssize_t)sizeof id) {
		close(fd);
		printf("%08x\n", id);
		return 0;
	}
	if (fd >= 0)
		close(fd);
	if (gethostname(host, sizeof host) == 0) {
		unsigned h = 2166136261u;
		const char *p;
		for (p = host; *p; p++)
			h = (h ^ (unsigned char)*p) * 16777619u;
		id = h;
	}
	printf("%08x\n", id);
	return 0;
}
