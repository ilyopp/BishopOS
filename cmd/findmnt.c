#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void unescape(char *s)
{
	char *o = s;
	for (; *s; s++)
		if (*s == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] && s[3]) {
			*o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
			s += 3;
		} else
			*o++ = *s;
	*o = 0;
}

int main(int argc, char **argv)
{
	FILE *f = fopen("/proc/self/mounts", "r");
	char line[4096], *src, *dir, *type, *opts, *save;
	const char *want = NULL, *wtype = NULL;
	int i, noheading = 0, found = 0;
	for (i = 1; i < argc; i++)
		if (!strcmp(argv[i], "-n"))
			noheading = 1;
		else if (!strcmp(argv[i], "-t") && i + 1 < argc)
			wtype = argv[++i];
		else if (argv[i][0] == '-') {
			fprintf(stderr, "usage: findmnt [-n] [-t TYPE] [TARGET|SOURCE]\n");
			return 1;
		} else
			want = argv[i];
	if (!f) {
		perror("findmnt: /proc/self/mounts");
		return 1;
	}
	while (fgets(line, sizeof line, f)) {
		if (!(src = strtok_r(line, " ", &save)) || !(dir = strtok_r(NULL, " ", &save)) ||
		    !(type = strtok_r(NULL, " ", &save)) || !(opts = strtok_r(NULL, " ", &save)))
			continue;
		unescape(dir);
		unescape(src);
		if (wtype && strcmp(type, wtype))
			continue;
		if (want && strcmp(want, dir) && strcmp(want, src))
			continue;
		if (!found++ && !noheading)
			printf("%-30s %-20s %-10s %s\n", "TARGET", "SOURCE", "FSTYPE", "OPTIONS");
		printf("%-30s %-20s %-10s %s\n", dir, src, type, opts);
	}
	fclose(f);
	return found ? 0 : 1;
}
