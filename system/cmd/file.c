#include <blkid.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

static const struct magic {
	int off, len;
	const char *bytes, *desc;
} magics[] = {
	{ 0, 2, "\x1f\x8b", "gzip compressed data" },
	{ 0, 6, "\xfd" "7zXZ\0", "XZ compressed data" },
	{ 0, 4, "\x28\xb5\x2f\xfd", "Zstandard compressed data" },
	{ 0, 3, "BZh", "bzip2 compressed data" },
	{ 0, 4, "PK\x03\x04", "Zip archive data" },
	{ 0, 6, "7z\xbc\xaf\x27\x1c", "7-zip archive data" },
	{ 0, 8, "!<arch>\n", "current ar archive" },
	{ 257, 5, "ustar", "POSIX tar archive" },
	{ 0, 5, "%PDF-", "PDF document" },
	{ 0, 8, "\x89PNG\r\n\x1a\n", "PNG image data" },
	{ 0, 3, "\xff\xd8\xff", "JPEG image data" },
	{ 0, 6, "GIF87a", "GIF image data, version 87a" },
	{ 0, 6, "GIF89a", "GIF image data, version 89a" },
	{ 0, 2, "BM", "PC bitmap" },
	{ 8, 4, "WEBP", "RIFF (little-endian) data, Web/P image" },
	{ 8, 4, "WAVE", "RIFF (little-endian) data, WAVE audio" },
	{ 0, 4, "OggS", "Ogg data" },
	{ 0, 4, "fLaC", "FLAC audio bitstream data" },
	{ 0, 3, "ID3", "Audio file with ID3 version 2" },
	{ 4, 4, "ftyp", "ISO Media" },
	{ 0, 4, "\x1a\x45\xdf\xa3", "Matroska data" },
	{ 0, 4, "\x00\x61\x73\x6d", "WebAssembly (wasm) binary module" },
	{ 0, 4, "\xca\xfe\xba\xbe", "Java class data or Mach-O universal binary" },
	{ 0, 2, "MZ", "PE32 executable (MS Windows)" },
	{ 0, 4, "\x7f" "ELF", NULL },
	{ 32769, 5, "CD001", "ISO 9660 CD-ROM filesystem data" },
	{ 0, 16, "SQLite format 3\0", "SQLite 3.x database" },
	{ 0, 6, "070701", "ASCII cpio archive (SVR4 with no CRC)" },
};

static void elf(const unsigned char *b, size_t n)
{
	static const struct {
		int m;
		const char *name;
	} machines[] = { { 3, "Intel 80386" }, { 40, "ARM" }, { 62, "x86-64" }, { 183, "ARM aarch64" }, { 243, "RISC-V" } };
	int bits = b[4] == 2 ? 64 : 32, le = b[5] == 1, type = le ? b[16] | b[17] << 8 : b[17] | b[16] << 8;
	int mach = le ? b[18] | b[19] << 8 : b[19] | b[18] << 8, i, dyn = 0;
	const char *mname = "unknown arch";
	for (i = 0; i < (int)(sizeof machines / sizeof *machines); i++)
		if (machines[i].m == mach)
			mname = machines[i].name;
	if (bits == 64 && le && n >= 64) {
		unsigned long long phoff = 0;
		unsigned phnum = b[56] | b[57] << 8, phsz = b[54] | b[55] << 8;
		memcpy(&phoff, b + 32, 8);
		for (i = 0; i < (int)phnum && phoff + (unsigned long long)(i + 1) * phsz <= n; i++)
			if ((b[phoff + i * phsz] | b[phoff + i * phsz + 1] << 8) == 3)
				dyn = 1;
	}
	printf("ELF %d-bit %s %s, %s", bits, le ? "LSB" : "MSB",
	       type == 1 ? "relocatable" : type == 2 ? "executable" : type == 3 ? "pie executable" : type == 4 ? "core file" : "file",
	       mname);
	if (type == 2 || type == 3)
		printf(", %s", dyn ? "dynamically linked" : "statically linked");
	putchar('\n');
}

static void text(const unsigned char *b, size_t n, int full, int exec)
{
	size_t i;
	int utf8 = 0, crlf = 0, longest = 0, cur = 0;
	for (i = 0; i < n; i++) {
		unsigned char c = b[i];
		if (c == '\n') {
			if (i && b[i - 1] == '\r')
				crlf = 1;
			cur = 0;
			continue;
		}
		if (++cur > longest)
			longest = cur;
		if (c >= 0x80) {
			int k = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : -1, j;
			if (k < 0 || (full && i + k >= n))
				goto data;
			for (j = 1; j <= k && i + j < n; j++)
				if ((b[i + j] & 0xc0) != 0x80)
					goto data;
			utf8 = 1;
			i += k;
			continue;
		}
		if (c < 32 && c != '\t' && c != '\r' && c != '\f' && c != 27 && c != '\b')
			goto data;
	}
	if (n >= 2 && b[0] == '#' && b[1] == '!') {
		char interp[128];
		size_t l = strcspn((const char *)b + 2, " \n");
		const char *p = (const char *)b + 2, *base;
		snprintf(interp, sizeof interp, "%.*s", (int)(l < 127 ? l : 127), p);
		base = strrchr(interp, '/') ? strrchr(interp, '/') + 1 : interp;
		if (!strcmp(base, "env")) {
			p += l;
			while (*p == ' ')
				p++;
			snprintf(interp, sizeof interp, "%.*s", (int)strcspn(p, " \n"), p);
			base = interp;
		}
		printf("%s script, ", base);
	}
	printf("%s text%s%s%s\n", utf8 ? "Unicode text, UTF-8" : "ASCII", exec ? " executable" : "",
	       crlf ? ", with CRLF line terminators" : "",
	       longest > 300 ? ", with very long lines" : "");
	return;
data:
	puts("data");
}

static int one(const char *path, int follow)
{
	static unsigned char b[65536];
	struct stat st;
	char type[8], label[64], uuid[40];
	ssize_t n;
	int fd, i;
	printf("%s: ", path);
	if ((follow ? stat(path, &st) : lstat(path, &st)) < 0) {
		printf("cannot open `%s' (%s)\n", path, strerror(errno));
		return 1;
	}
	if (S_ISLNK(st.st_mode)) {
		char to[4096];
		ssize_t l = readlink(path, to, sizeof to - 1);
		to[l > 0 ? l : 0] = 0;
		printf("%ssymbolic link to %s\n", stat(path, &st) < 0 ? "broken " : "", to);
		return 0;
	}
	if (S_ISDIR(st.st_mode)) {
		puts("directory");
		return 0;
	}
	if (S_ISCHR(st.st_mode)) {
		printf("character special (%u/%u)\n", major(st.st_rdev), minor(st.st_rdev));
		return 0;
	}
	if (S_ISFIFO(st.st_mode)) {
		puts("fifo (named pipe)");
		return 0;
	}
	if (S_ISSOCK(st.st_mode)) {
		puts("socket");
		return 0;
	}
	if (S_ISBLK(st.st_mode) && !follow) {
		printf("block special (%u/%u)\n", major(st.st_rdev), minor(st.st_rdev));
		return 0;
	}
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0) {
		printf("cannot open `%s' (%s)\n", path, strerror(errno));
		return 1;
	}
	n = read(fd, b, sizeof b);
	close(fd);
	if (n <= 0) {
		puts(n == 0 ? "empty" : "cannot read");
		return n < 0;
	}
	if (n >= 0x210 && !memcmp(b + 0x202, "HdrS", 4)) {
		unsigned off = (unsigned)(b[0x20e] | b[0x20f] << 8) + 0x200;
		printf("Linux kernel x86 boot executable, bzImage");
		if (off < (unsigned)n - 1)
			printf(", version %.*s", (int)strcspn((const char *)b + off, " \n"), b + off);
		putchar('\n');
		return 0;
	}
	if (n >= 24 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) {
		printf("PNG image data, %u x %u\n", (unsigned)(b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]),
		       (unsigned)(b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23]));
		return 0;
	}
	for (i = 0; i < (int)(sizeof magics / sizeof *magics); i++) {
		const struct magic *m = &magics[i];
		if (n < m->off + m->len || memcmp(b + m->off, m->bytes, m->len))
			continue;
		if (!strcmp(m->bytes, "\x7f" "ELF")) {
			elf(b, (size_t)n);
			return 0;
		}
		puts(m->desc);
		return 0;
	}
	if (blk_probe(path, type, label, uuid) == 0) {
		printf("%s filesystem data", type);
		if (*uuid)
			printf(", UUID=%s", uuid);
		if (*label)
			printf(", volume name \"%s\"", label);
		putchar('\n');
		return 0;
	}
	if (n >= 520 && !memcmp(b + 512, "EFI PART", 8)) {
		puts("DOS/MBR boot sector; GPT partition table");
		return 0;
	}
	if (n >= 512 && b[510] == 0x55 && b[511] == 0xaa) {
		puts("DOS/MBR boot sector");
		return 0;
	}
	text(b, (size_t)n, n < (ssize_t)sizeof b, (st.st_mode & 0111) != 0);
	return 0;
}

int main(int argc, char **argv)
{
	int i = 1, follow = 0, status = 0;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		if (!strcmp(argv[i], "-L"))
			follow = 1;
		else if (!strcmp(argv[i], "-s"))
			follow = 1;
		else {
			fprintf(stderr, "usage: file [-L] [-s] FILE...\n");
			return 1;
		}
	if (i >= argc) {
		fprintf(stderr, "usage: file [-L] [-s] FILE...\n");
		return 1;
	}
	for (; i < argc; i++)
		status |= one(argv[i], follow);
	return status;
}
