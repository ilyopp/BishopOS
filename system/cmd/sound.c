#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define STATE "/var/lib/sound"
#define IOWR(nr, size) ((3UL << 30) | ((unsigned long)(size) << 16) | (0x55UL << 8) | (nr))
#define IOR(nr, size) ((2UL << 30) | ((unsigned long)(size) << 16) | (0x55UL << 8) | (nr))

struct elem_id {
	unsigned int numid;
	int iface;
	unsigned int device, subdevice;
	char name[44];
	unsigned int index;
};

struct elem_list {
	unsigned int offset, space, used, count;
	struct elem_id *pids;
	unsigned char reserved[50];
};

struct elem_info {
	struct elem_id id;
	int type;
	unsigned int access, count;
	int owner;
	union {
		struct {
			long min, max, step;
		} integer;
		unsigned char reserved[128];
	} value;
	unsigned char reserved[64];
};

struct elem_value {
	struct elem_id id;
	unsigned int indirect;
	union {
		long integer[128];
		unsigned char reserved[1024];
	} value;
	unsigned char reserved[128];
};

struct card_info {
	int card, pad;
	char id[16], driver[16], name[32], longname[80], reserved[16], mixername[80], components[128];
};

#define CARD_INFO IOR(0x01, sizeof(struct card_info))
#define ELEM_LIST IOWR(0x10, sizeof(struct elem_list))
#define ELEM_INFO IOWR(0x11, sizeof(struct elem_info))
#define ELEM_READ IOWR(0x12, sizeof(struct elem_value))
#define ELEM_WRITE IOWR(0x13, sizeof(struct elem_value))

enum { BOOLEAN = 1, INTEGER = 2 };

static const char *const outputs[] = { "Master", "PCM", "Speaker", "Headphone", "Front", "Line Out" };

static int elems(int fd, struct elem_id **out)
{
	struct elem_list l;
	memset(&l, 0, sizeof l);
	if (ioctl(fd, ELEM_LIST, &l) < 0 || !l.count)
		return 0;
	if (!(*out = calloc(l.count, sizeof **out)))
		return 0;
	l.space = l.count;
	l.pids = *out;
	if (ioctl(fd, ELEM_LIST, &l) < 0) {
		free(*out);
		return 0;
	}
	return (int)l.used;
}

static int info(int fd, const struct elem_id *id, struct elem_info *in)
{
	memset(in, 0, sizeof *in);
	in->id = *id;
	return ioctl(fd, ELEM_INFO, in);
}

static int get(int fd, const struct elem_id *id, struct elem_value *v)
{
	memset(v, 0, sizeof *v);
	v->id = *id;
	return ioctl(fd, ELEM_READ, v);
}

static int is_output(const char *name, const char *kind)
{
	size_t i, n;
	for (i = 0; i < sizeof outputs / sizeof *outputs; i++) {
		n = strlen(outputs[i]);
		if (!strncmp(name, outputs[i], n) && !strcmp(name + n, kind))
			return 1;
	}
	return 0;
}

static int percent(const struct elem_info *in, long v)
{
	long span = in->value.integer.max - in->value.integer.min;
	return span > 0 ? (int)((v - in->value.integer.min) * 100 / span) : 0;
}

static int set_controls(int fd, int vol, int on)
{
	struct elem_id *ids = NULL;
	int n = elems(fd, &ids), i, changed = 0;
	unsigned int c;
	for (i = 0; i < n; i++) {
		struct elem_info in;
		struct elem_value v;
		if (ids[i].iface != 2 || info(fd, &ids[i], &in) < 0 || get(fd, &ids[i], &v) < 0)
			continue;
		if (in.type == INTEGER && vol >= 0 && is_output(ids[i].name, " Playback Volume")) {
			for (c = 0; c < in.count && c < 128; c++)
				v.value.integer[c] = in.value.integer.min +
						     (in.value.integer.max - in.value.integer.min) * vol / 100;
			changed += ioctl(fd, ELEM_WRITE, &v) >= 0;
		} else if (in.type == BOOLEAN && on >= 0 && is_output(ids[i].name, " Playback Switch")) {
			for (c = 0; c < in.count && c < 128; c++)
				v.value.integer[c] = on == 2 ? !v.value.integer[c] : on;
			changed += ioctl(fd, ELEM_WRITE, &v) >= 0;
		}
	}
	free(ids);
	return changed;
}

static void show(int fd, int card)
{
	struct card_info ci;
	struct elem_id *ids = NULL;
	int n = elems(fd, &ids), i, vol = -1, on = -1;
	memset(&ci, 0, sizeof ci);
	ioctl(fd, CARD_INFO, &ci);
	for (i = 0; i < n; i++) {
		struct elem_info in;
		struct elem_value v;
		if (ids[i].iface != 2 || info(fd, &ids[i], &in) < 0 || get(fd, &ids[i], &v) < 0)
			continue;
		if (vol < 0 && in.type == INTEGER && is_output(ids[i].name, " Playback Volume"))
			vol = percent(&in, v.value.integer[0]);
		if (on < 0 && in.type == BOOLEAN && is_output(ids[i].name, " Playback Switch"))
			on = v.value.integer[0] != 0;
	}
	free(ids);
	printf("card %d: %s", card, *ci.name ? ci.name : "sound card");
	if (vol >= 0)
		printf(", volume %d%%", vol);
	if (on >= 0)
		printf(", %s", on ? "on" : "muted");
	printf("\n");
}

static void save(int vol, int on)
{
	FILE *f;
	mkdir(STATE, 0755);
	if ((f = fopen(STATE "/state.new", "w"))) {
		fprintf(f, "%d %d\n", vol, on);
		if (fclose(f) == 0)
			rename(STATE "/state.new", STATE "/state");
	}
}

int main(int argc, char **argv)
{
	DIR *d = opendir("/dev/snd");
	struct dirent *e;
	int vol = -1, on = -1, cards = 0, showing = argc == 1, restore = 0;
	char *end;
	if (argc > 2) {
		fprintf(stderr, "usage: sound [0-100|mute|unmute|toggle|restore]\n");
		return 2;
	}
	if (argc == 2) {
		long v = strtol(argv[1], &end, 10);
		if (!*end && end != argv[1] && v >= 0 && v <= 100) {
			vol = (int)v;
			on = 1;
		} else if (!strcmp(argv[1], "mute"))
			on = 0;
		else if (!strcmp(argv[1], "unmute"))
			on = 1;
		else if (!strcmp(argv[1], "toggle"))
			on = 2;
		else if (!strcmp(argv[1], "restore")) {
			FILE *f = fopen(STATE "/state", "r");
			restore = 1;
			vol = 80;
			on = 1;
			if (f) {
				char line[64];
				if (fgets(line, sizeof line, f)) {
					long a = strtol(line, &end, 10), b = strtol(end, &end, 10);
					if (a >= -1 && a <= 100 && b >= -1 && b <= 1) {
						vol = (int)a;
						on = (int)b;
					}
				}
				fclose(f);
			}
		} else {
			fprintf(stderr, "usage: sound [0-100|mute|unmute|toggle|restore]\n");
			return 2;
		}
	}
	while (d && (e = readdir(d))) {
		char path[300];
		int fd, card;
		if (strncmp(e->d_name, "controlC", 8))
			continue;
		card = atoi(e->d_name + 8);
		snprintf(path, sizeof path, "/dev/snd/%s", e->d_name);
		if ((fd = open(path, showing ? O_RDONLY | O_CLOEXEC : O_RDWR | O_CLOEXEC)) < 0) {
			fprintf(stderr, "sound: %s: %s\n", path, strerror(errno));
			continue;
		}
		if (!showing && !set_controls(fd, vol, on) && !restore)
			fprintf(stderr, "sound: card %d has no output control\n", card);
		show(fd, card);
		close(fd);
		cards++;
	}
	if (d)
		closedir(d);
	if (!cards) {
		if (!restore)
			fprintf(stderr, "sound: no sound card\n");
		return restore ? 0 : 1;
	}
	if (!showing && !restore && geteuid() == 0)
		save(vol >= 0 ? vol : -1, on == 2 ? -1 : on);
	return 0;
}
