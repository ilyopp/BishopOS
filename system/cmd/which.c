#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
	const char *path = getenv("PATH");
	int i, every = 0, status = 0;
	if (argc > 1 && !strcmp(argv[1], "-a")) {
		every = 1;
		argv++;
		argc--;
	}
	if (!path)
		path = "/bin:/sbin:/usr/bin:/usr/sbin";
	for (i = 1; i < argc; i++) {
		const char *p = path, *end;
		int found = 0;
		if (strchr(argv[i], '/')) {
			if (access(argv[i], X_OK) == 0) {
				puts(argv[i]);
				continue;
			}
			status = 1;
			continue;
		}
		for (; !found || every; p = end + 1) {
			char full[4096];
			struct stat st;
			end = strchr(p, ':');
			if (!end)
				end = p + strlen(p);
			snprintf(full, sizeof full, "%.*s/%s", end == p ? 1 : (int)(end - p), end == p ? "." : p, argv[i]);
			if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0) {
				puts(full);
				found = 1;
			}
			if (!*end)
				break;
		}
		if (!found)
			status = 1;
	}
	return status;
}
