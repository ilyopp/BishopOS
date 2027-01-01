#include <errno.h>
#include <fcntl.h>
#include <hash.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int quiet, status, alg = HASH_SHA256, hexlen = 64;
static const char *prog = "sha256sum";

static int hash_file(const char *name, char *hex)
{
	static unsigned char buf[65536];
	struct hash s;
	unsigned char d[HASH_MAX];
	int i;
	int fd = strcmp(name, "-") ? open(name, O_RDONLY | O_CLOEXEC) : 0;
	ssize_t n;
	if (fd < 0)
		return -1;
	hash_init(&s, alg);
	while ((n = read(fd, buf, sizeof buf)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (fd)
				close(fd);
			return -1;
		}
		hash_update(&s, buf, n);
	}
	if (fd)
		close(fd);
	hash_final(&s, d);
	for (i = 0; i < hexlen / 2; i++) {
		hex[2 * i] = "0123456789abcdef"[d[i] >> 4];
		hex[2 * i + 1] = "0123456789abcdef"[d[i] & 15];
	}
	hex[hexlen] = 0;
	return 0;
}

static int is_hex(const char *s)
{
	int i;
	for (i = 0; i < hexlen; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
			return 0;
	return 1;
}

static int check(const char *list)
{
	FILE *f = strcmp(list, "-") ? fopen(list, "r") : stdin;
	char line[8192], hex[2 * HASH_MAX + 1];
	int bad = 0, unreadable = 0, malformed = 0, ok = 0;
	if (!f) {
		dprintf(2, "%s: %s: %s\n", prog, list, strerror(errno));
		return 1;
	}
	while (fgets(line, sizeof line, f)) {
		size_t n = strlen(line);
		char *name;
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = 0;
		if ((int)n < hexlen + 2 || !is_hex(line) || line[hexlen] != ' ' || (line[hexlen + 1] != ' ' && line[hexlen + 1] != '*')) {
			malformed++;
			continue;
		}
		name = line + hexlen + 2;
		if (hash_file(name, hex) < 0) {
			if (!status)
				dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
			if (!status)
				printf("%s: FAILED open or read\n", name);
			unreadable++;
			continue;
		}
		if (strncasecmp(hex, line, hexlen)) {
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
			dprintf(2, "%s: WARNING: %d line%s improperly formatted\n", prog, malformed, malformed > 1 ? "s are" : " is");
		if (unreadable)
			dprintf(2, "%s: WARNING: %d listed file%s could not be read\n", prog, unreadable, unreadable > 1 ? "s" : "");
		if (bad)
			dprintf(2, "%s: WARNING: %d computed checksum%s did NOT match\n", prog, bad, bad > 1 ? "s" : "");
		if (!ok && !bad && !unreadable)
			dprintf(2, "%s: %s: no properly formatted checksum lines found\n", prog, list);
	}
	return bad || unreadable || (!ok && !bad && !unreadable) ? 1 : 0;
}

int main(int argc, char **argv)
{
	int i, docheck = 0, ret = 0, files = 0;
	char hex[2 * HASH_MAX + 1];
	const char *base = strrchr(argv[0], '/');
	base = base ? base + 1 : argv[0];
	if (!strcmp(base, "sha512sum") || !strcmp(base, "sha384sum") || !strcmp(base, "sha1sum") || !strcmp(base, "md5sum")) {
		prog = base;
		alg = base[0] == 'm' ? HASH_MD5 : base[3] == '1' ? HASH_SHA1 : base[3] == '5' ? HASH_SHA512 : HASH_SHA384;
		hexlen = 2 * hash_size(alg);
	}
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
			dprintf(2, "%s: invalid option -- '%s'\n", prog, argv[i] + 1);
			return 1;
		}
	}
	for (; i < argc || !files; i++, files++) {
		const char *name = i < argc ? argv[i] : "-";
		if (docheck) {
			ret |= check(name);
		} else if (hash_file(name, hex) < 0) {
			dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
			ret = 1;
		} else {
			printf("%s  %s\n", hex, name);
		}
		if (i >= argc)
			break;
	}
	return ret;
}
