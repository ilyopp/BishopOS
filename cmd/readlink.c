#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int canon(const char *path, int need, char *out)
{
	char rest[8192], link[4096], tmp[8192];
	struct stat st;
	size_t len, n;
	ssize_t r;
	int loops = 0;
	const char *p, *e;
	if (strlen(path) >= sizeof rest - 1)
		return -1;
	if (*path == '/') {
		strcpy(out, "");
	} else if (!getcwd(out, 4096)) {
		return -1;
	} else if (!strcmp(out, "/"))
		*out = 0;
	strcpy(rest, path);
	p = rest;
	for (;;) {
		while (*p == '/')
			p++;
		if (!*p)
			break;
		e = strchr(p, '/');
		n = e ? (size_t)(e - p) : strlen(p);
		if (n == 1 && *p == '.') {
			p += n;
			continue;
		}
		if (n == 2 && p[0] == '.' && p[1] == '.') {
			char *s = strrchr(out, '/');
			if (s)
				*s = 0;
			p += n;
			continue;
		}
		len = strlen(out);
		if (len + n + 2 >= 4096) {
			errno = ENAMETOOLONG;
			return -1;
		}
		out[len] = '/';
		memcpy(out + len + 1, p, n);
		out[len + 1 + n] = 0;
		p += n;
		while (*p == '/')
			p++;
		if (lstat(out, &st) < 0) {
			if (errno != ENOENT || need == 2 || (need == 1 && *p))
				return -1;
			continue;
		}
		if (!S_ISLNK(st.st_mode)) {
			if (*p && !S_ISDIR(st.st_mode)) {
				errno = ENOTDIR;
				if (need)
					return -1;
			}
			continue;
		}
		if (++loops > 40) {
			errno = ELOOP;
			return -1;
		}
		r = readlink(out, link, sizeof link - 1);
		if (r < 0)
			return -1;
		link[r] = 0;
		if (snprintf(tmp, sizeof tmp, "%s/%s", link, p) >= (int)sizeof tmp) {
			errno = ENAMETOOLONG;
			return -1;
		}
		strcpy(rest, tmp);
		p = rest;
		if (*link == '/')
			*out = 0;
		else
			*strrchr(out, '/') = 0;
	}
	if (!*out)
		strcpy(out, "/");
	return 0;
}

int main(int argc, char **argv)
{
	char buf[4096];
	ssize_t n;
	int c, i, ret = 0, newline = 1, mode = -1, verbose = 0;
	argv[0] = "readlink";
	while ((c = getopt(argc, argv, "nfemqsvz")) != -1) {
		switch (c) {
		case 'n': newline = 0; break;
		case 'f': mode = 1; break;
		case 'e': mode = 2; break;
		case 'm': mode = 0; break;
		case 'q': case 's': verbose = 0; break;
		case 'v': verbose = 1; break;
		default:
			dprintf(2, "Try 'readlink --help' for more information.\n");
			return 1;
		}
	}
	if (optind >= argc) {
		dprintf(2, "readlink: missing operand\nTry 'readlink --help' for more information.\n");
		return 1;
	}
	for (i = optind; i < argc; i++) {
		if (mode >= 0) {
			if (canon(argv[i], mode, buf) < 0) {
				if (verbose)
					dprintf(2, "readlink: %s: %s\n", argv[i], strerror(errno));
				ret = 1;
				continue;
			}
			n = strlen(buf);
		} else {
			n = readlink(argv[i], buf, sizeof buf);
			if (n < 0 || n == sizeof buf) {
				if (verbose)
					dprintf(2, "readlink: %s: %s\n", argv[i], n < 0 ? strerror(errno) : "File name too long");
				ret = 1;
				continue;
			}
		}
		printf("%.*s%s", (int)n, buf, newline || argc - optind > 1 ? "\n" : "");
	}
	return ret;
}
