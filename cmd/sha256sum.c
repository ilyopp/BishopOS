#include <errno.h>
#include <fcntl.h>
#include <sha256.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int quiet, status;

static int hash_file(const char *name, char hex[65])
{
	static unsigned char buf[65536];
	struct sha256 s;
	unsigned char d[32];
	int fd = strcmp(name, "-") ? open(name, O_RDONLY | O_CLOEXEC) : 0;
	ssize_t n;
	if (fd < 0)
		return -1;
	sha256_init(&s);
	while ((n = read(fd, buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (fd)
				close(fd);
			return -1;
		}
		sha256_update(&s, buf, n);
	}
	if (fd)
		close(fd);
	sha256_final(&s, d);
	sha256_hex(d, hex);
	return 0;
}

static int is_hex64(const char *s)
{
	int i;
	for (i = 0; i < 64; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
			return 0;
	return 1;
}

static int check(const char *list)
{
	FILE *f = strcmp(list, "-") ? fopen(list, "r") : stdin;
	char line[8192], hex[65];
	int bad = 0, unreadable = 0, malformed = 0, ok = 0;
	if (!f) {
		dprintf(2, "sha256sum: %s: %s\n", list, strerror(errno));
		return 1;
	}
	while (fgets(line, sizeof line, f)) {
		size_t n = strlen(line);
		char *name;
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = 0;
		if (n < 66 || !is_hex64(line) || line[64] != ' ' || (line[65] != ' ' && line[65] != '*')) {
			malformed++;
			continue;
		}
		name = line + 66;
		if (hash_file(name, hex) < 0) {
			if (!status)
				dprintf(2, "sha256sum: %s: %s\n", name, strerror(errno));
			if (!status)
				printf("%s: FAILED open or read\n", name);
			unreadable++;
			continue;
		}
		if (strncasecmp(hex, line, 64)) {
			bad++;
			if (!status)
				printf("%s: FAILED\n", name);
		} else {
			ok++;
			if (!quiet && !status)
				printf("%s: OK\n", name);
		}
	}
	if (f != stdin)
		fclose(f);
	fflush(stdout);
	if (!status) {
		if (malformed)
			dprintf(2, "sha256sum: WARNING: %d line%s improperly formatted\n", malformed, malformed > 1 ? "s are" : " is");
		if (unreadable)
			dprintf(2, "sha256sum: WARNING: %d listed file%s could not be read\n", unreadable, unreadable > 1 ? "s" : "");
		if (bad)
			dprintf(2, "sha256sum: WARNING: %d computed checksum%s did NOT match\n", bad, bad > 1 ? "s" : "");
		if (!ok && !bad && !unreadable)
			dprintf(2, "sha256sum: %s: no properly formatted checksum lines found\n", list);
	}
	return bad || unreadable || (!ok && !bad && !unreadable) ? 1 : 0;
}

int main(int argc, char **argv)
{
	int i, docheck = 0, ret = 0, files = 0;
	char hex[65];
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "--check"))
			docheck = 1;
		else if (!strcmp(argv[i], "--quiet"))
			quiet = 1;
		else if (!strcmp(argv[i], "--status"))
			status = 1;
		else if (!strcmp(argv[i], "-b") || !strcmp(argv[i], "-t"))
			;
		else {
			dprintf(2, "sha256sum: invalid option -- '%s'\n", argv[i] + 1);
			return 1;
		}
	}
	for (; i < argc || !files; i++, files++) {
		const char *name = i < argc ? argv[i] : "-";
		if (docheck) {
			ret |= check(name);
		} else if (hash_file(name, hex) < 0) {
			dprintf(2, "sha256sum: %s: %s\n", name, strerror(errno));
			ret = 1;
		} else {
			printf("%s  %s\n", hex, name);
		}
		if (i >= argc)
			break;
	}
	return ret;
}
