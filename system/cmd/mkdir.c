#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int verbose;
static long mode = -1;

static int one(const char *path, int may_exist)
{
	if (mkdir(path, 0777) < 0) {
		struct stat st;
		int e = errno;
		if (may_exist && stat(path, &st) == 0 && S_ISDIR(st.st_mode))
			return 0;
		errno = e;
		return -1;
	}
	if (verbose)
		printf("mkdir: created directory '%s'\n", path);
	return 1;
}

static int make(char *path, int parents)
{
	char *s;
	int made;
	if (!*path) {
		errno = ENOENT;
		return -1;
	}
	for (s = path + 1; parents && *s; s++) {
		if (*s != '/' || !s[1 + strspn(s + 1, "/")])
			continue;
		*s = 0;
		if (one(path, 1) < 0)
			return -1;
		*s = '/';
	}
	made = one(path, parents);
	if (made > 0 && mode >= 0 && chmod(path, (mode_t)mode) < 0)
		return -1;
	return made < 0 ? -1 : 0;
}

int main(int argc, char **argv)
{
	int c, i, parents = 0, ret = 0;
	char *end;
	while ((c = getopt(argc, argv, "pm:v")) != -1)
		switch (c) {
		case 'p': parents = 1; break;
		case 'v': verbose = 1; break;
		case 'm':
			mode = strtol(optarg, &end, 8);
			if (*end || end == optarg || mode < 0 || mode > 07777) {
				mode = 0777;
				for (end = optarg; *end; end++) {
					int who = 0, bits = 0, op;
					for (; *end && strchr("ugoa", *end); end++)
						who |= *end == 'u' ? 0700 : *end == 'g' ? 070 : *end == 'o' ? 07 : 0777;
					if (!who)
						who = 0777;
					op = *end;
					if (!op || !strchr("=+-", op))
						goto usage;
					for (end++; *end && *end != ','; end++) {
						if (*end == 'r')
							bits |= 0444;
						else if (*end == 'w')
							bits |= 0222;
						else if (*end == 'x' || *end == 'X')
							bits |= 0111;
						else
							goto usage;
					}
					mode = op == '=' ? (mode & ~who) | (bits & who) : op == '+' ? mode | (bits & who) : mode & ~(bits & who);
					if (!*end)
						break;
				}
			}
			break;
		default:
			goto usage;
		}
	if (optind == argc)
		goto usage;
	for (i = optind; i < argc; i++)
		if (make(argv[i], parents) < 0) {
			dprintf(2, "mkdir: %s: %s\n", argv[i], strerror(errno));
			ret = 1;
		}
	return ret;
usage:
	dprintf(2, "usage: mkdir [-pv] [-m MODE] DIR...\n");
	return 2;
}
