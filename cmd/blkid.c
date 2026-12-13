#include <blkid.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *only, *find_label, *find_uuid;
static int value;

static int show(const char *dev)
{
	char type[8], label[64], uuid[40];
	if (blk_probe(dev, type, label, uuid) < 0)
		return 0;
	if (find_label || find_uuid) {
		if ((find_label && !strcmp(label, find_label)) || (find_uuid && !strcasecmp(uuid, find_uuid))) {
			puts(dev);
			return 1;
		}
		return 0;
	}
	if (only) {
		const char *v = !strcasecmp(only, "TYPE") ? type : !strcasecmp(only, "LABEL") ? label : !strcasecmp(only, "UUID") ? uuid : "";
		if (!*v)
			return 0;
		if (value)
			puts(v);
		else
			printf("%s: %s=\"%s\"\n", dev, only, v);
		return 1;
	}
	if (value) {
		if (*label)
			puts(label);
		if (*uuid)
			puts(uuid);
		puts(type);
		return 1;
	}
	printf("%s:", dev);
	if (*label)
		printf(" LABEL=\"%s\"", label);
	if (*uuid)
		printf(" UUID=\"%s\"", uuid);
	printf(" TYPE=\"%s\"\n", type);
	return 1;
}

static int cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(int argc, char **argv)
{
	int c, found = 0;
	while ((c = getopt(argc, argv, "s:o:L:U:")) != -1)
		switch (c) {
		case 's': only = optarg; break;
		case 'o':
			if (strcmp(optarg, "value") && strcmp(optarg, "full")) {
				fprintf(stderr, "blkid: -o value or -o full\n");
				return 2;
			}
			value = !strcmp(optarg, "value");
			break;
		case 'L': find_label = optarg; break;
		case 'U': find_uuid = optarg; break;
		default:
			fprintf(stderr, "usage: blkid [-s TAG] [-o value] [-L LABEL | -U UUID] [DEVICE...]\n");
			return 2;
		}
	if (optind < argc) {
		for (; optind < argc; optind++)
			found += show(argv[optind]);
	} else {
		DIR *d = opendir("/sys/class/block");
		struct dirent *e;
		char *names[512];
		int n = 0, i;
		while (d && (e = readdir(d)) && n < 512)
			if (e->d_name[0] != '.')
				names[n++] = strdup(e->d_name);
		if (d)
			closedir(d);
		qsort(names, n, sizeof *names, cmp);
		for (i = 0; i < n; i++) {
			char dev[300];
			snprintf(dev, sizeof dev, "/dev/%s", names[i]);
			if (!(find_label || find_uuid) || !found)
				found += show(dev);
			free(names[i]);
		}
	}
	return found ? 0 : 2;
}
