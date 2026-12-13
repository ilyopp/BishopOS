#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int recursive, nofollow, verbose, status;
static long uid = -1, gid = -1;

static int apply(const char *path, int top)
{
	struct stat st;
	if (lstat(path, &st) < 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return status = 1;
	}
	if ((nofollow || (!top && S_ISLNK(st.st_mode)) ? lchown(path, (unsigned)uid, (unsigned)gid) :
							   chown(path, (unsigned)uid, (unsigned)gid)) < 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		status = 1;
	} else if (verbose)
		printf("changed ownership of '%s'\n", path);
	if (recursive && S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *e;
		if (!d) {
			fprintf(stderr, "%s: %s\n", path, strerror(errno));
			return status = 1;
		}
		while ((e = readdir(d))) {
			char *sub;
			size_t l;
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			l = strlen(path) + strlen(e->d_name) + 2;
			if (!(sub = malloc(l))) {
				perror("chown");
				exit(1);
			}
			snprintf(sub, l, "%s/%s", path, e->d_name);
			apply(sub, 0);
			free(sub);
		}
		closedir(d);
	}
	return status;
}

static long lookup(const char *s, int group)
{
	char *end;
	long v;
	if (!*s)
		return -1;
	if (group) {
		struct group *g = getgrnam(s);
		if (g)
			return g->gr_gid;
	} else {
		struct passwd *p = getpwnam(s);
		if (p)
			return p->pw_uid;
	}
	v = strtol(s, &end, 10);
	if (*end || v < 0) {
		fprintf(stderr, "invalid %s: %s\n", group ? "group" : "user", s);
		exit(1);
	}
	return v;
}

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int c, chgrp = !strcmp(me, "chgrp");
	char *spec, *colon;
	while ((c = getopt(argc, argv, "Rhv")) != -1)
		switch (c) {
		case 'R': recursive = 1; break;
		case 'h': nofollow = 1; break;
		case 'v': verbose = 1; break;
		default: goto usage;
		}
	if (optind + 2 > argc)
		goto usage;
	spec = argv[optind++];
	if (chgrp)
		gid = lookup(spec, 1);
	else {
		colon = strchr(spec, ':');
		if (!colon)
			colon = strchr(spec, '.');
		if (colon)
			*colon = 0;
		uid = lookup(spec, 0);
		if (colon) {
			if (colon[1])
				gid = lookup(colon + 1, 1);
			else if (uid >= 0) {
				struct passwd *p = getpwuid((uid_t)uid);
				gid = p ? (long)p->pw_gid : -1;
			}
		}
	}
	for (; optind < argc; optind++)
		apply(argv[optind], 1);
	return status;
usage:
	fprintf(stderr, chgrp ? "usage: chgrp [-R] [-h] [-v] GROUP FILE...\n" : "usage: chown [-R] [-h] [-v] OWNER[:GROUP] FILE...\n");
	return 1;
}
