#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define VARS "/sys/firmware/efi/efivars"
#define GLOBAL "8be4df61-93ca-11d2-aa0d-00e098032b8c"
#define FS_IOC_GETFLAGS 0x80086601
#define FS_IOC_SETFLAGS 0x40086602
#define FS_IMMUTABLE_FL 0x10
#define BLKSSZGET 0x1268

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "efiboot: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static uint64_t get(const unsigned char *p, int n)
{
	uint64_t v = 0;
	while (n--)
		v = v << 8 | p[n];
	return v;
}

static void put(unsigned char *p, uint64_t v, int n)
{
	while (n--) {
		*p++ = v;
		v >>= 8;
	}
}

static size_t read_var(const char *name, unsigned char *buf, size_t size)
{
	char path[256];
	int fd;
	ssize_t n;
	snprintf(path, sizeof path, VARS "/%s-" GLOBAL, name);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return 0;
	n = read(fd, buf, size);
	close(fd);
	return n > 4 ? n - 4 : 0;
}

static void write_var(const char *name, const unsigned char *data, size_t len)
{
	char path[256];
	unsigned char *buf = malloc(len + 4);
	int fd, flags;
	if (!buf)
		die("out of memory");
	snprintf(path, sizeof path, VARS "/%s-" GLOBAL, name);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) >= 0) {
		if (ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0 && (flags & FS_IMMUTABLE_FL)) {
			flags &= ~FS_IMMUTABLE_FL;
			ioctl(fd, FS_IOC_SETFLAGS, &flags);
		}
		close(fd);
	}
	put(buf, 7, 4);
	memcpy(buf + 4, data, len);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)) < 0 || write(fd, buf, len + 4) != (ssize_t)(len + 4))
		die("%s: %s", name, strerror(errno));
	close(fd);
	free(buf);
}

static size_t utf16(unsigned char *out, const char *s)
{
	size_t n = 0;
	for (; *s; s++, n += 2)
		put(out + n, (unsigned char)*s, 2);
	put(out + n, 0, 2);
	return n + 2;
}

static void describe(const unsigned char *opt, size_t len, char *out, size_t size)
{
	size_t i = 6, o = 0;
	while (i + 1 < len && (opt[i] || opt[i + 1]) && o + 1 < size) {
		out[o++] = opt[i] < 128 && !opt[i + 1] ? opt[i] : '?';
		i += 2;
	}
	out[o] = 0;
}

static int list(void)
{
	unsigned char order[512], opt[4096];
	size_t n = read_var("BootOrder", order, sizeof order), i;
	if (access(VARS, F_OK) < 0)
		die("this computer did not start in EFI mode");
	for (i = 0; i + 1 < n; i += 2) {
		char name[16], desc[128];
		size_t l;
		snprintf(name, sizeof name, "Boot%04X", (unsigned)get(order + 4 + i, 2));
		l = read_var(name, opt, sizeof opt);
		describe(opt + 4, l, desc, sizeof desc);
		printf("%s %s\n", name, l ? desc : "(missing)");
	}
	return 0;
}

static int add(const char *disk, int part, const char *path, const char *label, const char *args)
{
	unsigned char hdr[512], ent[128], opt[4096], order[4096], cur[4096];
	int fd = open(disk, O_RDONLY | O_CLOEXEC), ss = 512, num = -1, i;
	uint64_t table;
	size_t len = 0, fl, olen;
	char name[16];
	if (fd < 0)
		die("%s: %s", disk, strerror(errno));
	ioctl(fd, BLKSSZGET, &ss);
	if (pread(fd, hdr, 512, ss) != 512 || memcmp(hdr, "EFI PART", 8))
		die("%s has no GPT partition table", disk);
	table = get(hdr + 72, 8);
	if (part < 1 || part > (int)get(hdr + 80, 4) ||
	    pread(fd, ent, 128, table * ss + (uint64_t)(part - 1) * get(hdr + 84, 4)) != 128 || !get(ent, 8))
		die("%s has no partition %d", disk, part);
	close(fd);
	put(opt, 1, 4);
	len = 6;
	len += utf16(opt + len, label);
	fl = len;
	opt[len] = 4;
	opt[len + 1] = 1;
	put(opt + len + 2, 42, 2);
	put(opt + len + 4, part, 4);
	memcpy(opt + len + 8, ent + 32, 8);
	put(opt + len + 16, get(ent + 40, 8) - get(ent + 32, 8) + 1, 8);
	memcpy(opt + len + 24, ent + 16, 16);
	opt[len + 40] = 2;
	opt[len + 41] = 2;
	len += 42;
	opt[len] = 4;
	opt[len + 1] = 4;
	put(opt + len + 2, 4 + 2 * (strlen(path) + 1), 2);
	{
		size_t k;
		for (k = 0; path[k]; k++)
			put(opt + len + 4 + 2 * k, path[k] == '/' ? '\\' : (unsigned char)path[k], 2);
		put(opt + len + 4 + 2 * k, 0, 2);
	}
	len += 4 + 2 * (strlen(path) + 1);
	opt[len] = 0x7f;
	opt[len + 1] = 0xff;
	put(opt + len + 2, 4, 2);
	len += 4;
	put(opt + 4, len - fl, 2);
	if (args && *args) {
		size_t k;
		for (k = 0; args[k] && len + 4 < sizeof opt; k++, len += 2)
			put(opt + len, (unsigned char)args[k], 2);
		put(opt + len, 0, 2);
		len += 2;
	}
	olen = read_var("BootOrder", order, sizeof order);
	for (i = 0; i < 0x10000 && num < 0; i++) {
		size_t l;
		char desc[128];
		snprintf(name, sizeof name, "Boot%04X", i);
		l = read_var(name, cur, sizeof cur);
		describe(cur + 4, l, desc, sizeof desc);
		if (l > 4 && !strcmp(desc, label)) {
			size_t k;
			for (k = 4; k + 42 <= l; k++)
				if (!memcmp(cur + k, opt + fl, 42)) {
					num = i;
					break;
				}
		}
	}
	for (i = 0; i < 0x10000 && num < 0; i++) {
		snprintf(name, sizeof name, "Boot%04X", i);
		if (!read_var(name, cur, sizeof cur))
			num = i;
	}
	snprintf(name, sizeof name, "Boot%04X", num);
	write_var(name, opt, len);
	{
		unsigned char neworder[4096];
		size_t n = 2, k;
		put(neworder, num, 2);
		for (k = 0; k + 1 < olen && n + 2 <= sizeof neworder; k += 2)
			if (get(order + 4 + k, 2) != (uint64_t)num) {
				memcpy(neworder + n, order + 4 + k, 2);
				n += 2;
			}
		write_var("BootOrder", neworder, n);
	}
	printf("%s %s\n", name, label);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 1)
		return list();
	if ((argc == 6 || argc == 7) && !strcmp(argv[1], "add")) {
		if (access(VARS, F_OK) < 0)
			die("this computer did not start in EFI mode");
		return add(argv[2], atoi(argv[3]), argv[4], argv[5], argc == 7 ? argv[6] : NULL);
	}
	fprintf(stderr, "usage: efiboot                                    list the boot entries in order\n"
			"       efiboot add DISK PART PATH LABEL [ARGS]   start PATH of partition PART first\n");
	return 2;
}
