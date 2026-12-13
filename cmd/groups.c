#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void show(const char *user, gid_t base, int prefix)
{
	gid_t list[256];
	int n = 256, i, k;
	if (prefix)
		printf("%s : ", user);
	if (getgrouplist(user, base, list, &n) < 0)
		n = 256;
	for (i = 0; i < n; i++) {
		struct group *g = getgrgid(list[i]);
		for (k = 0; k < i && list[k] != list[i]; k++)
			;
		if (k < i)
			continue;
		if (g)
			printf("%s%s", i ? " " : "", g->gr_name);
		else
			printf("%s%u", i ? " " : "", (unsigned)list[i]);
	}
	putchar('\n');
}

int main(int argc, char **argv)
{
	int i, status = 0;
	if (argc < 2) {
		struct passwd *p = getpwuid(getuid());
		if (!p) {
			fprintf(stderr, "groups: cannot find your name\n");
			return 1;
		}
		show(p->pw_name, getgid(), 0);
		return 0;
	}
	for (i = 1; i < argc; i++) {
		struct passwd *p = getpwnam(argv[i]);
		if (!p) {
			fprintf(stderr, "groups: %s: no such user\n", argv[i]);
			status = 1;
			continue;
		}
		show(p->pw_name, p->pw_gid, 1);
	}
	return status;
}
