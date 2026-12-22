#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static mode_t mode = 0755;
static long uid = -1, gid = -1;
static int verbose;

static int mkdirs(char *path, mode_t m)
{
	char *p;
	struct stat st;
	for (p = path + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			if (mkdir(path, 0755) < 0 && errno != EEXIST) {
				fprintf(stderr, "install: %s: %s\n", path, strerror(errno));
				*p = '/';
				return -1;
			}
			*p = '/';
		}
	if (mkdir(path, m) < 0 && (errno != EEXIST || stat(path, &st) < 0 || !S_ISDIR(st.st_mode))) {
		fprintf(stderr, "install: %s: %s\n", path, strerror(errno));
		return -1;
	}
	if (chmod(path, m) < 0 || ((uid >= 0 || gid >= 0) && chown(path, (unsigned)uid, (unsigned)gid) < 0)) {
		fprintf(stderr, "install: %s: %s\n", path, strerror(errno));
		return -1;
	}
	return 0;
}

static int keep_times;

static int copy(const char *from, const char *to)
{
	char buf[65536], tmp[4096];
	int in, out;
	struct stat st;
	ssize_t n;
	if (snprintf(tmp, sizeof tmp, "%s.installXXXXXX", to) >= (int)sizeof tmp)
		return -1;
	if ((in = open(from, O_RDONLY | O_CLOEXEC)) < 0) {
		fprintf(stderr, "install: %s: %s\n", from, strerror(errno));
		return -1;
	}
	if ((out = mkstemp(tmp)) < 0) {
		fprintf(stderr, "install: %s: %s\n", to, strerror(errno));
		close(in);
		return -1;
	}
	while ((n = read(in, buf, sizeof buf)) > 0)
		for (ssize_t o = 0; o < n;) {
			ssize_t w = write(out, buf + o, n - o);
			if (w <= 0)
				goto fail;
			o += w;
		}
	if (n < 0 || fchmod(out, mode) < 0 || ((uid >= 0 || gid >= 0) && fchown(out, (unsigned)uid, (unsigned)gid) < 0) ||
	    close(out) < 0)
		goto fail;
	if (keep_times && fstat(in, &st) == 0) {
		struct timespec t[2] = { { st.st_atime, 0 }, { st.st_mtime, 0 } };
		utimensat(AT_FDCWD, tmp, t, 0);
	}
	close(in);
	if (rename(tmp, to) < 0) {
		fprintf(stderr, "install: %s: %s\n", to, strerror(errno));
		unlink(tmp);
		return -1;
	}
	if (verbose)
		printf("'%s' -> '%s'\n", from, to);
	return 0;
fail:
	fprintf(stderr, "install: %s: %s\n", to, strerror(errno));
	close(in);
	close(out);
	unlink(tmp);
	return -1;
}

int main(int argc, char **argv)
{
	int c, plain = 0, times = 0, into = 0, dirs = 0, makeparents = 0, status = 0, i;
	const char *target = NULL;
	char *end;
	struct stat st;
	while ((c = getopt(argc, argv, "dDm:o:g:t:vcsTCpb")) != -1)
		switch (c) {
		case 'd': dirs = 1; break;
		case 'D': makeparents = 1; break;
		case 'm':
			mode = (mode_t)strtol(optarg, &end, 8);
			if (*end || mode > 07777)
				goto usage;
			break;
		case 'o': {
			struct passwd *p = getpwnam(optarg);
			uid = p ? (long)p->pw_uid : strtol(optarg, &end, 10);
			if (!p && *end)
				goto usage;
			break;
		}
		case 'g': {
			struct group *g = getgrnam(optarg);
			gid = g ? (long)g->gr_gid : strtol(optarg, &end, 10);
			if (!g && *end)
				goto usage;
			break;
		}
		case 't': target = optarg; into = 1; break;
		case 'v': verbose = 1; break;
		case 'T': plain = 1; break;
		case 'p': times = 1; break;
		case 'b':
		case 'C':
		case 'c':
		case 's': break;
		default: goto usage;
		}
	keep_times = times;
	if (dirs) {
		if (optind >= argc)
			goto usage;
		for (; optind < argc; optind++)
			if (mkdirs(argv[optind], mode) < 0)
				status = 1;
		return status;
	}
	if (!target) {
		if (argc - optind < 2)
			goto usage;
		target = argv[--argc];
	}
	if (makeparents) {
		char tmp[4096], *slash;
		snprintf(tmp, sizeof tmp, "%s", target);
		if (into || argc - optind > 1 || (!plain && stat(target, &st) == 0 && S_ISDIR(st.st_mode)) || target[strlen(target) - 1] == '/') {
			mode_t m = mode;
			mode = 0755;
			if (mkdirs(tmp, 0755) < 0)
				return 1;
			mode = m;
		} else if ((slash = strrchr(tmp, '/')) && slash != tmp) {
			mode_t m = mode;
			*slash = 0;
			if (stat(tmp, &st) < 0) {
				long u = uid, g = gid;
				uid = gid = -1;
				if (mkdirs(tmp, 0755) < 0)
					return 1;
				uid = u;
				gid = g;
			}
			mode = m;
		}
	}
	if (!plain && stat(target, &st) == 0 && S_ISDIR(st.st_mode)) {
		for (i = optind; i < argc; i++) {
			char dest[4096];
			const char *base = strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i];
			snprintf(dest, sizeof dest, "%s/%s", target, base);
			if (copy(argv[i], dest) < 0)
				status = 1;
		}
		return status;
	}
	if (argc - optind != 1) {
		fprintf(stderr, "install: %s: not a directory\n", target);
		return 1;
	}
	return copy(argv[optind], target) < 0;
usage:
	fprintf(stderr, "usage: install [-D] [-m MODE] [-o OWNER] [-g GROUP] [-pTv] FILE... DEST | -t DIR FILE... | -d DIR...\n");
	return 1;
}
