#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define ESP "/boot/efi"
#define CFG ESP "/EFI/bishop/boot.cfg"
#define VARS "/sys/firmware/efi/efivars/"
#define GLOBAL "-8be4df61-93ca-11d2-aa0d-00e098032b8c"

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "bishop-boot: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static unsigned char *slurp(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY);
	unsigned char *buf = NULL;
	size_t cap = 0;
	ssize_t n;
	*len = 0;
	if (fd < 0)
		die("%s: %s", path, strerror(errno));
	for (;;) {
		if (*len == cap && !(buf = realloc(buf, cap = cap * 2 + 65536)))
			die("out of memory");
		if ((n = read(fd, buf + *len, cap - *len)) <= 0)
			break;
		*len += n;
	}
	close(fd);
	if (n < 0)
		die("%s: %s", path, strerror(errno));
	return buf;
}

static void at(int fd, uint64_t lba, void *buf, size_t len, int wr)
{
	ssize_t n = wr ? pwrite(fd, buf, len, lba * 512) : pread(fd, buf, len, lba * 512);
	if (n != (ssize_t)len)
		die("cannot %s sector %llu: %s", wr ? "write" : "read", (unsigned long long)lba, n < 0 ? strerror(errno) : "short");
}

static uint64_t le(const unsigned char *p, int n)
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

static int bios(const char *dev, const char *dir)
{
	char path[4096];
	unsigned char mbr[512], hdr[512], *code, *stage, *old, *ents;
	size_t clen, slen, i;
	uint64_t start, end, low = UINT64_MAX, count;
	int fd;
	snprintf(path, sizeof path, "%s/mbr.bin", dir);
	code = slurp(path, &clen);
	snprintf(path, sizeof path, "%s/bios.bin", dir);
	stage = slurp(path, &slen);
	if (clen != 440 || slen < 16 || memcmp(stage + 2, "BISHOPBOOT", 10))
		die("%s: not the Bishop boot files", dir);
	if ((fd = open(dev, O_RDWR)) < 0)
		die("%s: %s", dev, strerror(errno));
	at(fd, 0, mbr, 512, 0);
	if (mbr[510] != 0x55 || mbr[511] != 0xaa)
		die("%s: no partition table", dev);
	if (mbr[450] == 0xee) {
		uint64_t elba, n, esz;
		at(fd, 1, hdr, 512, 0);
		if (memcmp(hdr, "EFI PART", 8))
			die("%s: the GPT header is missing", dev);
		elba = le(hdr + 72, 8);
		n = le(hdr + 80, 4);
		esz = le(hdr + 84, 4);
		if (esz < 128 || esz > 4096 || n > 1024)
			die("%s: unusual GPT", dev);
		start = elba + (n * esz + 511) / 512;
		if (!(ents = malloc(n * esz)))
			die("out of memory");
		at(fd, elba, ents, n * esz, 0);
		for (i = 0; i < n; i++) {
			unsigned char *e = ents + i * esz;
			uint64_t s = le(e + 32, 8);
			int used = 0, k;
			for (k = 0; k < 16; k++)
				used |= e[k];
			if (used && s < low)
				low = s;
		}
		free(ents);
	} else {
		start = 1;
		for (i = 0; i < 4; i++) {
			unsigned char *p = mbr + 446 + 16 * i;
			uint64_t s = le(p + 8, 4);
			if (p[4] && p[4] != 0xcd && s < low)
				low = s;
		}
	}
	count = (slen + 511) / 512;
	end = start + count;
	if (end > low)
		die("%s: no room before the first partition (%llu sectors needed from %llu)", dev, (unsigned long long)count,
		    (unsigned long long)start);
	if (!(old = calloc(count, 512)))
		die("out of memory");
	at(fd, start, old, count * 512, 0);
	if (memcmp(old + 2, "BISHOPBOOT", 10))
		for (i = 0; i < count * 512; i++)
			if (old[i])
				die("%s: sectors %llu to %llu are in use by something else", dev, (unsigned long long)start,
				    (unsigned long long)end - 1);
	memset(old, 0, count * 512);
	memcpy(old, stage, slen);
	at(fd, start, old, count * 512, 1);
	memcpy(mbr, code, 440);
	put(mbr + 0x1a2, count, 2);
	put(mbr + 0x1a8, start, 8);
	at(fd, 0, mbr, 512, 1);
	if (fsync(fd) < 0 && errno != EINVAL)
		die("%s: %s", dev, strerror(errno));
	close(fd);
	printf("%s: BIOS boot code written (sectors %llu to %llu)\n", dev, (unsigned long long)start, (unsigned long long)end - 1);
	return 0;
}

static size_t read_var(const char *name, unsigned char *buf, size_t size)
{
	char path[256];
	int fd;
	ssize_t n;
	snprintf(path, sizeof path, VARS "%s" GLOBAL, name);
	if ((fd = open(path, O_RDONLY)) < 0)
		return 0;
	n = read(fd, buf, size);
	close(fd);
	return n > 4 ? (size_t)n : 0;
}

static void current_options(char *out, size_t size)
{
	unsigned char cur[16], opt[4096];
	char name[16];
	size_t n, i, fl, k = 0;
	*out = 0;
	if (read_var("BootCurrent", cur, sizeof cur) < 6)
		return;
	snprintf(name, sizeof name, "Boot%04X", (unsigned)le(cur + 4, 2));
	if ((n = read_var(name, opt, sizeof opt)) < 10)
		return;
	fl = le(opt + 8, 2);
	for (i = 10; i + 1 < n && (opt[i] || opt[i + 1]); i += 2)
		;
	for (i += 2 + fl; i + 1 < n && (opt[i] || opt[i + 1]) && k + 1 < size; i += 2)
		if (opt[i] >= 32 && opt[i] < 127 && !opt[i + 1])
			out[k++] = opt[i];
	out[k] = 0;
}

static void cmdline_root(char *out, size_t size)
{
	char buf[4096], *p, *last = NULL;
	int fd = open("/proc/cmdline", O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, buf, sizeof buf - 1);
	if (fd >= 0)
		close(fd);
	buf[n > 0 ? n : 0] = 0;
	for (p = buf; (p = strstr(p, "root=")); p++)
		if (p == buf || p[-1] == ' ')
			last = p;
	*out = 0;
	if (last)
		snprintf(out, size, "%.*s", (int)strcspn(last, " \n"), last);
}

static int esp_device(char *disk, size_t size, int *part)
{
	FILE *f = fopen("/proc/mounts", "r");
	char dev[256], dir[256], link[512], line[1024], *slash, *a, *b;
	int found = 0, fd;
	ssize_t n;
	while (f && fgets(line, sizeof line, f)) {
		a = line;
		if (!(b = strchr(a, ' ')))
			continue;
		*b++ = 0;
		b[strcspn(b, " ")] = 0;
		if (!strcmp(b, ESP) && !strncmp(a, "/dev/", 5) && strlen(a) < sizeof dev) {
			strcpy(dev, a);
			found = 1;
			break;
		}
	}
	if (f)
		fclose(f);
	if (!found)
		return -1;
	snprintf(link, sizeof link, "/sys/class/block/%s/partition", dev + 5);
	if ((fd = open(link, O_RDONLY)) < 0)
		return -1;
	n = read(fd, dir, sizeof dir - 1);
	close(fd);
	dir[n > 0 ? n : 0] = 0;
	*part = atoi(dir);
	snprintf(dir, sizeof dir, "/sys/class/block/%s", dev + 5);
	if ((n = readlink(dir, link, sizeof link - 1)) <= 0)
		return -1;
	link[n] = 0;
	if (!(slash = strrchr(link, '/')))
		return -1;
	*slash = 0;
	if (!(slash = strrchr(link, '/')))
		return -1;
	snprintf(disk, size, "/dev/%s", slash + 1);
	return *part > 0 ? 0 : -1;
}

static int copy_synced(const char *from, const char *to)
{
	char tmp[512];
	size_t len;
	unsigned char *buf = slurp(from, &len);
	int fd;
	snprintf(tmp, sizeof tmp, "%s.new", to);
	if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0 || write(fd, buf, len) != (ssize_t)len || fsync(fd) < 0) {
		if (fd >= 0)
			close(fd);
		unlink(tmp);
		free(buf);
		return -1;
	}
	close(fd);
	free(buf);
	return rename(tmp, to);
}

static int has(const unsigned char *buf, size_t len, const char *text)
{
	size_t n = strlen(text), i;
	for (i = 0; i + n <= len; i++)
		if (!memcmp(buf + i, text, n))
			return 1;
	return 0;
}

static void fix_fallback(void)
{
	const char *fb = ESP "/EFI/BOOT/BOOTX64.EFI", *ours = ESP "/EFI/bishop/bishop-boot.efi";
	unsigned char *cur, *menu;
	size_t clen, mlen;
	int kernel, old_menu;
	if (access(fb, F_OK) < 0)
		return;
	cur = slurp(fb, &clen);
	menu = slurp(ours, &mlen);
	kernel = clen > 0x210 && !memcmp(cur + 0x202, "HdrS", 4);
	old_menu = has(cur, clen, "Up/Down choose, Enter start") && (clen != mlen || memcmp(cur, menu, clen));
	free(cur);
	free(menu);
	if (!kernel && !old_menu)
		return;
	if (copy_synced(ours, fb) < 0)
		fprintf(stderr, "bishop-boot: %s: %s\n", fb, strerror(errno));
	else if (kernel)
		printf("%s now opens the Bishop boot menu\n", fb);
}

static int old_entry(void)
{
	unsigned char order[1024], opt[4096];
	const char *want = "\\bishop\\bishop.efi";
	char name[16];
	size_t n = read_var("BootOrder", order, sizeof order), m, i, k, w = strlen(want);
	for (i = 4; i + 1 < n; i += 2) {
		snprintf(name, sizeof name, "Boot%04X", (unsigned)le(order + i, 2));
		m = read_var(name, opt, sizeof opt);
		for (k = 4; k + 2 * w <= m; k++) {
			size_t j;
			for (j = 0; j < w && (opt[k + 2 * j] | 0x20) == (want[j] | 0x20) && !opt[k + 2 * j + 1]; j++)
				;
			if (j == w)
				return 1;
		}
	}
	return 0;
}

static int setup(void)
{
	char opts[1024], root[300], disk[64], num[16];
	struct stat st;
	FILE *f;
	int part, pid, status;
	if (access(ESP "/EFI/bishop/bishop-boot.efi", F_OK) < 0 || stat(ESP "/EFI/bishop/bishop.efi", &st) < 0)
		die(ESP " has no Bishop boot loader or kernel");
	fix_fallback();
	if (access(CFG, F_OK) == 0) {
		if (!old_entry())
			return 0;
	} else {
		current_options(opts, sizeof opts);
		if (!strstr(opts, "root=")) {
			cmdline_root(root, sizeof root);
			if (!*root || strchr(root, ','))
				die("the root of this system cannot be found, nothing was changed");
			snprintf(opts, sizeof opts, "%s", root);
		}
		if (!(f = fopen(CFG ".new", "w")))
			die(CFG ": %s", strerror(errno));
		fprintf(f, "timeout 3\ntitle Bishop OS\noptions %s\ntitle Bishop OS (rescue)\noptions %s loglevel=7\n", opts, opts);
		if (fflush(f) || fsync(fileno(f)) < 0 || fclose(f) || rename(CFG ".new", CFG) < 0)
			die(CFG ": %s", strerror(errno));
		sync();
		printf("Boot menu written to " CFG "\n");
	}
	if (access("/sys/firmware/efi", F_OK) || esp_device(disk, sizeof disk, &part) < 0)
		return 0;
	snprintf(num, sizeof num, "%d", part);
	if ((pid = fork()) == 0) {
		char *a[] = { "efiboot", "add", disk, num, "/EFI/bishop/bishop-boot.efi", "Bishop", NULL };
		execvp(a[0], a);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status))
		die("the firmware boot entry was not changed: choose EFI/bishop/bishop-boot.efi in the firmware menu");
	printf("The computer now starts with the Bishop boot menu\n");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 3 && argc <= 4 && !strcmp(argv[1], "bios"))
		return bios(argv[2], argc == 4 ? argv[3] : "/usr/lib/bishop-boot");
	if (argc == 2 && !strcmp(argv[1], "setup")) {
		if (geteuid())
			die("run it as root");
		return setup();
	}
	fprintf(stderr, "usage: bishop-boot bios DEVICE [DIR]\n"
			"  make a disk with an EFI system partition start Bishop on a BIOS computer\n"
			"       bishop-boot setup\n"
			"  start this installed system through the boot menu (once; nothing happens when it is done)\n");
	return 2;
}
