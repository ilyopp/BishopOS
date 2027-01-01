#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

int main(int argc, char **argv)
{
	struct utsname u;
	const char *fields[5];
	int show[5] = { 0 }, i, j, any = 0, first = 1;

	for (i = 1; i < argc; i++) {
		if (argv[i][0] != '-') {
			dprintf(2, "usage: uname [-asnrvm]\n");
			return 2;
		}
		for (j = 1; argv[i][j]; j++) {
			const char *p = strchr("snrvm", argv[i][j]);
			if (argv[i][j] == 'a')
				show[0] = show[1] = show[2] = show[3] = show[4] = 1;
			else if (p)
				show[p - "snrvm"] = 1;
			else {
				dprintf(2, "uname: unknown option -%c\n", argv[i][j]);
				return 2;
			}
		}
	}
	if (uname(&u) < 0) {
		dprintf(2, "uname: %s\n", strerror(errno));
		return 1;
	}
	fields[0] = u.sysname;
	fields[1] = u.nodename;
	fields[2] = u.release;
	fields[3] = u.version;
	fields[4] = u.machine;
	for (i = 0; i < 5; i++)
		any |= show[i];
	if (!any)
		show[0] = 1;
	for (i = 0; i < 5; i++) {
		if (!show[i])
			continue;
		printf("%s%s", first ? "" : " ", fields[i]);
		first = 0;
	}
	printf("\n");
	return 0;
}
