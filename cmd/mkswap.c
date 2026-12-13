#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#define PAGE 4096
#define BLKGETSIZE64 0x80081272

static int fail(const char *path)
{
	dprintf(2, "mkswap: %s: %s\n", path, strerror(errno));
	return 1;
}

static int make_file(const char *path, long long mib)
{
	static char zero[1 << 20];
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	long long i;
	if (fd < 0)
		return fail(path);
	for (i = 0; i < mib; i++)
		if (write(fd, zero, sizeof zero) != (ssize_t)sizeof zero) {
			fail(path);
			close(fd);
			unlink(path);
			return 1;
		}
	if (fsync(fd) < 0 || close(fd) < 0)
		return fail(path);
	return 0;
}

int main(int argc, char **argv)
{
	unsigned char page[PAGE], uuid[16];
	const char *label = "", *path;
	unsigned long long size = 0;
	unsigned int pages;
	struct stat st;
	int i = 1, fd;

	if (argc > 2 && !strcmp(argv[1], "-L")) {
		label = argv[2];
		i = 3;
	}
	if (argc - i < 1 || argc - i > 2 || strlen(label) > 15) {
		dprintf(2, "usage: mkswap [-L label] DEVICE|FILE [MiB]   with MiB, FILE is created with that size\n");
		return 2;
	}
	path = argv[i];
	if (argc - i == 2) {
		char *end;
		long long mib = strtoll(argv[i + 1], &end, 10);
		if (*end || mib < 1) {
			dprintf(2, "mkswap: %s: not a size in MiB\n", argv[i + 1]);
			return 2;
		}
		if (make_file(path, mib))
			return 1;
	}
	if ((fd = open(path, O_RDWR | O_CLOEXEC)) < 0 || fstat(fd, &st) < 0)
		return fail(path);
	if (S_ISBLK(st.st_mode)) {
		if (ioctl(fd, BLKGETSIZE64, &size) < 0)
			return fail(path);
	} else if (S_ISREG(st.st_mode))
		size = st.st_size;
	if (size / PAGE < 10) {
		dprintf(2, "mkswap: %s: too small for swap\n", path);
		return 1;
	}
	pages = size / PAGE > 0xffffffffULL ? 0xffffffffU : (unsigned int)(size / PAGE);
	if (getrandom(uuid, 16, 0) != 16)
		return fail("getrandom");
	uuid[6] = (uuid[6] & 0x0f) | 0x40;
	uuid[8] = (uuid[8] & 0x3f) | 0x80;
	memset(page, 0, sizeof page);
	page[1024] = 1;
	pages--;
	memcpy(page + 1028, &pages, 4);
	memcpy(page + 1036, uuid, 16);
	memcpy(page + 1052, label, strlen(label));
	memcpy(page + PAGE - 10, "SWAPSPACE2", 10);
	if (pwrite(fd, page, PAGE, 0) != PAGE || fsync(fd) < 0)
		return fail(path);
	close(fd);
	for (i = 0; i < 16; i++)
		printf("%02x%s", uuid[i], i == 3 || i == 5 || i == 7 || i == 9 ? "-" : "");
	printf("\n");
	return 0;
}
