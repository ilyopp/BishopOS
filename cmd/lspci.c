#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *classes[] = {
	[0x00] = "Unclassified device", [0x01] = "Mass storage controller", [0x02] = "Network controller",
	[0x03] = "Display controller", [0x04] = "Multimedia controller", [0x05] = "Memory controller",
	[0x06] = "Bridge", [0x07] = "Communication controller", [0x08] = "Generic system peripheral",
	[0x09] = "Input device controller", [0x0a] = "Docking station", [0x0b] = "Processor",
	[0x0c] = "Serial bus controller", [0x0d] = "Wireless controller", [0x0e] = "Intelligent controller",
	[0x0f] = "Satellite communications controller", [0x10] = "Encryption controller",
	[0x11] = "Signal processing controller", [0x12] = "Processing accelerators",
};

static unsigned long hex(const char *dir, const char *name)
{
	char path[512], buf[32] = "";
	FILE *f;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	if ((f = fopen(path, "r"))) {
		if (!fgets(buf, sizeof buf, f))
			buf[0] = 0;
		fclose(f);
	}
	return strtoul(buf, NULL, 16);
}

static int cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(int argc, char **argv)
{
	DIR *d = opendir("/sys/bus/pci/devices");
	struct dirent *e;
	char *names[512];
	int n = 0, i, k = argc > 1 && !strcmp(argv[1], "-k");
	if (!d) {
		perror("lspci: /sys/bus/pci/devices");
		return 1;
	}
	while ((e = readdir(d)) && n < 512)
		if (e->d_name[0] != '.')
			names[n++] = strdup(e->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, cmp);
	for (i = 0; i < n; i++) {
		char dir[512], link[512];
		unsigned long cls;
		ssize_t l;
		snprintf(dir, sizeof dir, "/sys/bus/pci/devices/%s", names[i]);
		cls = hex(dir, "class");
		printf("%s %s [%04lx]: [%04lx:%04lx] (rev %02lx)\n", names[i] + 5,
		       (cls >> 16) < sizeof classes / sizeof *classes && classes[cls >> 16] ? classes[cls >> 16] : "Device",
		       cls >> 8, hex(dir, "vendor"), hex(dir, "device"), hex(dir, "revision"));
		if (k) {
			snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/driver");
			if ((l = readlink(dir, link, sizeof link - 1)) > 0) {
				link[l] = 0;
				printf("\tKernel driver in use: %s\n", strrchr(link, '/') + 1);
			}
		}
	}
	return 0;
}
