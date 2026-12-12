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

int main(int argc, char **argv)
{
	unsigned char flags[256], keys[256];
	char path[256];
	int in, con, t, k, bad = 0;
	if (argc == 1)
		return list();
	if (argc != 2 || strchr(argv[1], '/') || argv[1][0] == '.') {
		fprintf(stderr, "usage: keymap [name]   without a name, list the keyboard layouts\n");
		return 2;
	}
	snprintf(path, sizeof path, DIR_MAPS "/%s.bmap", argv[1]);
	if ((in = open(path, O_RDONLY | O_CLOEXEC)) < 0) {
		fprintf(stderr, "keymap: no layout %s (keymap lists them)\n", argv[1]);
		return 1;
	}
	if (read(in, path, 8) != 8 || memcmp(path, "bkeymap", 7) || read(in, flags, 256) != 256) {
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
