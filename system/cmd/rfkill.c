#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void get(const char *dev, const char *name, char *out, size_t n)
{
	char path[300];
	FILE *f;
	snprintf(path, sizeof path, "/sys/class/rfkill/%s/%s", dev, name);
	*out = 0;
	if ((f = fopen(path, "r"))) {
		if (!fgets(out, (int)n, f))
			*out = 0;
		fclose(f);
	}
	out[strcspn(out, "\n")] = 0;
}

int main(int argc, char **argv)
{
	DIR *d = opendir("/sys/class/rfkill");
	struct dirent *e;
	int action = -1, status = 0, header = 0, matched = 0;
	const char *target = NULL;
	if (argc > 1) {
		if (!strcmp(argv[1], "block"))
			action = 1;
		else if (!strcmp(argv[1], "unblock"))
			action = 0;
		else if (strcmp(argv[1], "list"))
			goto usage;
		if (action >= 0 && argc != 3)
			goto usage;
		target = argc > 2 ? argv[2] : NULL;
	}
	if (!d) {
		if (action < 0)
			return 0;
		fprintf(stderr, "rfkill: no wireless devices\n");
		return 1;
	}
	while ((e = readdir(d))) {
		char type[32], name[64], soft[8], hard[8];
		const char *id = e->d_name + 6;
		if (strncmp(e->d_name, "rfkill", 6))
			continue;
		get(e->d_name, "type", type, sizeof type);
		if (target && strcmp(target, "all") && strcmp(target, id) && strcmp(target, type) &&
		    !(!strcmp(target, "wifi") && !strcmp(type, "wlan")))
			continue;
		matched++;
		if (action >= 0) {
			char path[300];
			FILE *f;
			snprintf(path, sizeof path, "/sys/class/rfkill/%s/soft", e->d_name);
			if (!(f = fopen(path, "w")) || fprintf(f, "%d", action) < 0 || fclose(f)) {
				fprintf(stderr, "rfkill: %s: %s\n", e->d_name, strerror(errno));
				status = 1;
			}
			continue;
		}
		get(e->d_name, "name", name, sizeof name);
		get(e->d_name, "soft", soft, sizeof soft);
		get(e->d_name, "hard", hard, sizeof hard);
		if (!header++)
			printf("%3s %-10s %-10s %-10s %s\n", "ID", "TYPE", "DEVICE", "SOFT", "HARD");
		printf("%3s %-10s %-10s %-10s %s\n", id, type, name, !strcmp(soft, "1") ? "blocked" : "unblocked",
		       !strcmp(hard, "1") ? "blocked" : "unblocked");
	}
	closedir(d);
	if (target && !matched) {
		fprintf(stderr, "rfkill: %s: no such device\n", target);
		return 1;
	}
	return status;
usage:
	fprintf(stderr, "usage: rfkill [list [ID|TYPE]] | block|unblock ID|TYPE|all\n");
	return 1;
}
