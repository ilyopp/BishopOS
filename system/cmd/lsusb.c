#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void get(const char *dir, const char *name, char *buf, size_t n)
{
	char path[512];
	FILE *f;
	size_t l;
	snprintf(path, sizeof path, "/sys/bus/usb/devices/%s/%s", dir, name);
	buf[0] = 0;
	if ((f = fopen(path, "r"))) {
		if (!fgets(buf, n, f))
			buf[0] = 0;
		fclose(f);
	}
	l = strlen(buf);
	if (l && buf[l - 1] == '\n')
		buf[l - 1] = 0;
}

static long key(const char *name)
{
	char bus[16], dev[16];
	get(name, "busnum", bus, sizeof bus);
	get(name, "devnum", dev, sizeof dev);
	return atol(bus) * 1000 + atol(dev);
}

static int cmp(const void *a, const void *b)
{
	long x = key(*(char *const *)a), y = key(*(char *const *)b);
	return (x > y) - (x < y);
}

int main(void)
{
	DIR *d = opendir("/sys/bus/usb/devices");
	struct dirent *e;
	char *names[512];
	int n = 0, i;
	if (!d) {
		perror("lsusb: /sys/bus/usb/devices");
		return 1;
	}
	while ((e = readdir(d)) && n < 512)
		if (e->d_name[0] != '.' && !strchr(e->d_name, ':'))
			names[n++] = strdup(e->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, cmp);
	for (i = 0; i < n; i++) {
		char bus[16], dev[16], vid[16], pid[16], maker[128], product[128];
		get(names[i], "busnum", bus, sizeof bus);
		get(names[i], "devnum", dev, sizeof dev);
		get(names[i], "idVendor", vid, sizeof vid);
		get(names[i], "idProduct", pid, sizeof pid);
		get(names[i], "manufacturer", maker, sizeof maker);
		get(names[i], "product", product, sizeof product);
		printf("Bus %03d Device %03d: ID %s:%s %s%s%s\n", atoi(bus), atoi(dev), vid, pid, maker, *maker ? " " : "", product);
	}
	return 0;
}
