#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <grp.h>
#include <unistd.h>

static char *lookup(const char *file, long id, long *gid)
{
	static char line[1024];
	FILE *f = fopen(file, "r");
	if (!f)
		return NULL;
	while (fgets(line, sizeof line, f)) {
		char *name = line, *f2, *f3, *f4;
		if (!(f2 = strchr(name, ':')) || !(f3 = strchr(f2 + 1, ':')))
			continue;
		*f2 = 0;
		if (strtol(f3 + 1, NULL, 10) != id)
			continue;
		if (gid) {
			f4 = strchr(f3 + 1, ':');
			*gid = f4 ? strtol(f4 + 1, NULL, 10) : -1;
		}
		fclose(f);
		return name;
	}
	fclose(f);
	return NULL;
}

static long find_user(const char *name, long *gid)
{
	char line[1024];
	FILE *f = fopen("/etc/passwd", "r");
	size_t l = strlen(name);
	long uid = -1;
	if (!f)
		return -1;
	while (fgets(line, sizeof line, f))
		if (!strncmp(line, name, l) && line[l] == ':') {
			char *p = strchr(line + l + 1, ':'), *q = p ? strchr(p + 1, ':') : NULL;
			if (p && q) {
				uid = strtol(p + 1, NULL, 10);
				*gid = strtol(q + 1, NULL, 10);
			}
			break;
		}
	fclose(f);
	return uid;
}

static void show(const char *file, long id, int names)
{
	char *n = names ? lookup(file, id, NULL) : NULL;
	if (n)
		printf("%s", n);
	else
		printf("%ld", id);
}

int main(int argc, char **argv)
{
	int u = 0, g = 0, all = 0, names = 0, i, n, k;
	long uid = geteuid(), gid = getegid();
	gid_t groups[256];
	const char *base = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	if (!strcmp(base, "whoami"))
		u = names = 1;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *f;
		for (f = argv[i] + 1; *f; f++)
			switch (*f) {
			case 'u': u = 1; break;
			case 'g': g = 1; break;
			case 'G': all = 1; break;
			case 'n': names = 1; break;
			case 'r': break;
			default:
				dprintf(2, "usage: id [-u|-g|-G] [-n] [user]\n");
				return 2;
			}
	}
	if (i < argc) {
		if ((uid = find_user(argv[i], &gid)) < 0) {
			dprintf(2, "id: %s: no such user\n", argv[i]);
			return 1;
		}
		n = 256;
		if (getgrouplist(argv[i], gid, groups, &n) < 0)
			n = 256;
	} else
		n = getgroups(256, groups);
	if (u || g) {
		show(u ? "/etc/passwd" : "/etc/group", u ? uid : gid, names);
		putchar('\n');
		return 0;
	}
	if (all) {
		show("/etc/group", gid, names);
		for (k = 0; k < n; k++)
			if (groups[k] != (gid_t)gid) {
				putchar(' ');
				show("/etc/group", groups[k], names);
			}
		putchar('\n');
		return 0;
	}
	printf("uid=%ld", uid);
	if (lookup("/etc/passwd", uid, NULL))
		printf("(%s)", lookup("/etc/passwd", uid, NULL));
	printf(" gid=%ld", gid);
	if (lookup("/etc/group", gid, NULL))
		printf("(%s)", lookup("/etc/group", gid, NULL));
	if (n > 0) {
		printf(" groups=");
		for (k = 0; k < n; k++) {
			printf("%s%ld", k ? "," : "", (long)groups[k]);
			if (lookup("/etc/group", groups[k], NULL))
				printf("(%s)", lookup("/etc/group", groups[k], NULL));
		}
	}
	putchar('\n');
	return 0;
}
