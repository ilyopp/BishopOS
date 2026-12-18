#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define DIR_MAPS "/usr/share/keymaps"
#define KDSKBENT 0x4b47

struct kbentry {
	unsigned char table, index;
	unsigned short value;
};

static int list(void)
{
	DIR *d = opendir(DIR_MAPS);
	struct dirent *e;
	if (!d) {
		fprintf(stderr, "keymap: %s: %s\n", DIR_MAPS, strerror(errno));
		return 1;
	}
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name);
		if (l > 5 && !strcmp(e->d_name + l - 5, ".bmap"))
			printf("%.*s\n", (int)(l - 5), e->d_name);
	}
	closedir(d);
	return 0;
}

static const char *guess(void)
{
	static const char *const map[][2] = { { "fr-ch", "fr_CH-latin1" }, { "de-ch", "de_CH-latin1" }, { "fr-be", "be-latin1" },
					      { "nl-be", "be-latin1" }, { "en-gb", "uk" }, { "fr", "fr" }, { "de", "de-latin1" },
					      { "es", "es" }, { "it", "it" } };
	static char buf[4096];
	char lang[16] = "", *p;
	int fd, n, i;
	size_t k;
	if ((fd = open("/proc/cmdline", O_RDONLY)) >= 0) {
		n = read(fd, buf, sizeof buf - 1);
		close(fd);
		buf[n > 0 ? n : 0] = 0;
		for (p = buf; (p = strstr(p, "keymap=")); p++)
			if (p == buf || p[-1] == ' ') {
				p += 7;
				p[strcspn(p, " \n")] = 0;
				if (*p && !strchr(p, '/') && *p != '.')
					return p;
			}
	}
	if ((fd = open("/sys/firmware/efi/efivars/PlatformLang-8be4df61-93ca-11d2-aa0d-00e098032b8c", O_RDONLY)) >= 0) {
		n = read(fd, buf, sizeof buf - 1);
		close(fd);
		for (i = 4, k = 0; i < n && buf[i] && k < sizeof lang - 1; i++)
			lang[k++] = buf[i] >= 'A' && buf[i] <= 'Z' ? buf[i] + 32 : buf[i];
		lang[k] = 0;
	}
	for (k = 0; *lang && k < sizeof map / sizeof *map; k++)
		if (!strncmp(lang, map[k][0], strlen(map[k][0])))
			return map[k][1];
	return "us";
}

int main(int argc, char **argv)
{
	unsigned char flags[256], keys[256];
	char path[256];
	int in, con, t, k, bad = 0;
	if (argc == 1)
		return list();
	if (argc == 2 && !strcmp(argv[1], "guess")) {
		puts(guess());
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "auto")) {
		argv[1] = (char *)guess();
		puts(argv[1]);
	}
	if (argc != 2 || strchr(argv[1], '/') || argv[1][0] == '.') {
		fprintf(stderr, "usage: keymap [name|auto|guess]   without a name, list the keyboard layouts;\n"
				"  auto loads the layout of the firmware language (or keymap= on the kernel line), guess only prints it\n");
		return 2;
	}
	snprintf(path, sizeof path, DIR_MAPS "/%s.bmap", argv[1]);
	if ((in = open(path, O_RDONLY | O_CLOEXEC)) < 0) {
		fprintf(stderr, "keymap: no layout %s (keymap lists them)\n", argv[1]);
		return 1;
	}
	if (read(in, path, 7) != 7 || memcmp(path, "bkeymap", 7) || read(in, flags, 256) != 256) {
		fprintf(stderr, "keymap: %s.bmap is damaged\n", argv[1]);
		return 1;
	}
	if ((con = open("/dev/tty0", O_RDWR | O_CLOEXEC)) < 0 && (con = open("/dev/console", O_RDWR | O_CLOEXEC)) < 0) {
		fprintf(stderr, "keymap: no console: %s\n", strerror(errno));
		return 1;
	}
	for (t = 0; t < 256; t++) {
		if (!flags[t])
			continue;
		if (read(in, keys, 256) != 256) {
			fprintf(stderr, "keymap: %s.bmap is damaged\n", argv[1]);
			return 1;
		}
		for (k = 0; k < 128; k++) {
			struct kbentry e = { t, k, keys[2 * k] | keys[2 * k + 1] << 8 };
			if (ioctl(con, KDSKBENT, &e) < 0 && errno != EINVAL && !bad++)
				fprintf(stderr, "keymap: %s\n", strerror(errno));
		}
	}
	if (bad)
		fprintf(stderr, "keymap: %d keys refused by the kernel\n", bad);
	return bad > 0;
}
