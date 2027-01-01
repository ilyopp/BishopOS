#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SUPPLY "/sys/class/power_supply"
#define LIGHT "/sys/class/backlight"

static int get(const char *dir, const char *name, const char *file, char *buf, size_t size)
{
	char path[600];
	ssize_t n;
	int fd;
	snprintf(path, sizeof path, "%s/%s/%s", dir, name, file);
	if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	buf[strcspn(buf, "\n")] = 0;
	return 0;
}

static int put(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC), ok;
	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	if (!ok) {
		int e = errno;
		close(fd);
		errno = e;
		return -1;
	}
	close(fd);
	return 0;
}

static int batteries(void)
{
	DIR *d = opendir(SUPPLY);
	struct dirent *e;
	char type[32], charge[32], status[64], online[8], model[128];
	int n = 0;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || get(SUPPLY, e->d_name, "type", type, sizeof type) < 0)
			continue;
		if (!strcmp(type, "Battery") && get(SUPPLY, e->d_name, "capacity", charge, sizeof charge) == 0) {
			if (get(SUPPLY, e->d_name, "status", status, sizeof status) < 0)
				strcpy(status, "Unknown");
			if (get(SUPPLY, e->d_name, "model_name", model, sizeof model) < 0)
				*model = 0;
			printf("%s: %s%%, %s%s%s\n", e->d_name, charge, status, *model ? ", " : "", model);
			n++;
		} else if (!strcmp(type, "Mains") && get(SUPPLY, e->d_name, "online", online, sizeof online) == 0) {
			printf("%s: %s\n", e->d_name, *online == '1' ? "plugged in" : "unplugged");
			n++;
		}
	}
	if (d)
		closedir(d);
	return n;
}

static int light(int percent)
{
	DIR *d = opendir(LIGHT);
	struct dirent *e;
	char path[600], text[32];
	int n = 0, bad = 0;
	while (d && (e = readdir(d))) {
		long max, now;
		if (e->d_name[0] == '.' || get(LIGHT, e->d_name, "max_brightness", text, sizeof text) < 0 || (max = atol(text)) <= 0)
			continue;
		n++;
		if (percent >= 0) {
			now = (max * percent + 50) / 100;
			snprintf(text, sizeof text, "%ld", now ? now : 1);
			snprintf(path, sizeof path, LIGHT "/%s/brightness", e->d_name);
			if (put(path, text) < 0) {
				fprintf(stderr, "power: %s: %s\n", e->d_name, strerror(errno));
				bad = 1;
			}
		} else if (get(LIGHT, e->d_name, "brightness", text, sizeof text) == 0)
			printf("%s: brightness %ld%%\n", e->d_name, (atol(text) * 100 + max / 2) / max);
	}
	if (d)
		closedir(d);
	if (percent >= 0 && !n) {
		fprintf(stderr, "power: no screen with a brightness setting\n");
		return 1;
	}
	return percent >= 0 ? bad : n;
}

static int usage(void)
{
	fprintf(stderr, "usage: power [suspend|brightness 1-100]\n");
	return 2;
}

int main(int argc, char **argv)
{
	if (argc == 1) {
		int n = batteries();
		n += light(-1);
		if (!n)
			printf("no battery and no brightness setting\n");
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "suspend")) {
		sync();
		if (put("/sys/power/state", "mem") < 0) {
			fprintf(stderr, "power: cannot suspend: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "brightness")) {
		char *end;
		long v = strtol(argv[2], &end, 10);
		if (*end || end == argv[2] || v < 1 || v > 100)
			return usage();
		return light((int)v);
	}
	return usage();
}
