#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/socket.h>
#include <time.h>
#include "screen.h"
#include "ui.h"

#define GREET_FONTS "/usr/share/fonts/inter/"

static const struct words {
	const char *code, *ask, *open, *wrong, *caps, *unlock, *days[7], *months[12];
} greet_words[] = {
	{ "en", "Password required", "No password: press Enter", "Wrong password", "Caps Lock is on", "Press a key to unlock",
	  { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" },
	  { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" } },
	{ "fr", "Mot de passe requis", "Aucun mot de passe : appuie sur Entrée", "Mot de passe incorrect", "Verrouillage majuscules activé", "Appuie sur une touche pour déverrouiller",
	  { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" },
	  { "janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre", "novembre", "décembre" } },
};

enum { NOTE_NONE, NOTE_WRONG, NOTE_CAPS };
enum { MOVE_IN, MOVE_DOT, MOVE_SHAKE, MOVE_ASK, MOVE_HOVER, MOVE_LIST, MOVE_USER, MOVES };

static struct {
	struct canvas c;
	struct screen *s;
	struct font light, text, bold;
	const struct words *w;
	float k, wide, high, fade, glow;
	int still, level, charging, wifi;
	long began[MOVES];
} greet;

static long greet_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000 + 1;
}

static void greet_move(int what)
{
	greet.began[what] = greet.still ? 0 : greet_now();
}

static float greet_step(int what)
{
	static const int lasts[MOVES] = { 280, 110, 360, 220, 130, 170, 180 };
	long gone = greet_now() - greet.began[what];
	if (!greet.began[what])
		return 1;
	if (gone < lasts[what])
		return (float)gone / lasts[what];
	greet.began[what] = 0;
	return 1;
}

static float greet_ease(int what)
{
	float t = 1 - greet_step(what);
	return 1 - t * t * t;
}

static int greet_busy(void)
{
	int i;
	for (i = 0; i < MOVES; i++)
		if (greet.began[i])
			return 1;
	return 0;
}

static void greet_settle(void)
{
	int i;
	for (i = 0; i < MOVES; i++)
		greet_step(i);
}

static int greet_line(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	int ok = f && fgets(buf, size, f);
	if (f)
		fclose(f);
	buf[ok ? strcspn(buf, "\n") : 0] = 0;
	return *buf != 0;
}

static int greet_open(void)
{
	char lang[32];
	size_t i;
	greet.w = greet_words;
	greet.fade = 1;
	greet.level = -1;
	greet.still = access("/etc/still", F_OK) == 0;
	greet_line("/etc/lang", lang, sizeof lang);
	for (i = 1; i < sizeof greet_words / sizeof *greet_words; i++)
		if (!strncmp(lang, greet_words[i].code, 2))
			greet.w = greet_words + i;
	return font_open(&greet.light, GREET_FONTS "InterDisplay-Light.ttf") < 0 || font_open(&greet.text, GREET_FONTS "Inter-Regular.ttf") < 0 ||
	       font_open(&greet.bold, GREET_FONTS "Inter-SemiBold.ttf") < 0 ? -1 : 0;
}

static void greet_size(struct screen *s, unsigned int *px)
{
	greet.s = s;
	greet.c.px = px;
	greet.c.w = s->w;
	greet.c.h = greet.c.to = s->h;
	greet.c.from = 0;
	greet.k = s->h / 1080.0f < s->w / 1500.0f ? s->h / 1080.0f : s->w / 1500.0f;
	greet.wide = s->w / greet.k;
	greet.high = s->h / greet.k;
}

static float greet_text(const struct font *f, float size, float x, float y, const char *s, int light)
{
	return ui_text(&greet.c, f, size * greet.k, x * greet.k, y * greet.k, s, shade(greet.s, light), greet.fade) / greet.k;
}

static float greet_wide(const struct font *f, float size, const char *s)
{
	return ui_text(NULL, f, size, 0, 0, s, 0, 0);
}

static void greet_box(float x, float y, float w, float h, float r, float line, int light, float alpha)
{
	float k = greet.k;
	ui_box(&greet.c, x * k, y * k, w * k, h * k, r * k, line * k, shade(greet.s, light), alpha * greet.fade);
}

static void greet_stroke(float x, float y, const float *p, int n, float width, int light)
{
	float q[32];
	int i;
	for (i = 0; i < 2 * n; i++)
		q[i] = (p[i] + (i & 1 ? y : x)) * greet.k;
	ui_stroke(&greet.c, q, n, width * greet.k, shade(greet.s, light), greet.fade);
}

static void greet_arc(float x, float y, float r, float from, float to, float width, int light)
{
	float k = greet.k;
	ui_arc(&greet.c, x * k, y * k, r * k, from, to, width * k, shade(greet.s, light), greet.fade);
}

static void greet_clock(float x, float y, float size, float date)
{
	char line[96];
	float to;
	time_t now = time(NULL);
	struct tm *tm = localtime(&now);
	if (!tm)
		return;
	snprintf(line, sizeof line, "%02d", tm->tm_hour);
	to = greet_text(&greet.light, size, x - size * 0.06f, y, line, 242);
	to = greet_text(&greet.light, size, to, y - size * 0.07f, ":", 242);
	snprintf(line, sizeof line, "%02d", tm->tm_min);
	greet_text(&greet.light, size, to, y, line, 242);
	snprintf(line, sizeof line, "%s %d %s", greet.w->days[tm->tm_wday], tm->tm_mday, greet.w->months[tm->tm_mon]);
	greet_text(&greet.text, date, x, y + date * 2.05f, line, 190);
}

static int greet_listen(int protocol)
{
	struct {
		unsigned short family, pad;
		unsigned int pid, groups;
	} me = { 16, 0, 0, 1 };
	int fd = socket(16, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, protocol);
	if (fd >= 0 && bind(fd, (struct sockaddr *)&me, sizeof me) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int greet_power(void)
{
	return greet_listen(15);
}

static int greet_links(void)
{
	return greet_listen(0);
}

static void greet_drain(int fd)
{
	char b[8192];
	int i;
	for (i = 0; i < 64 && read(fd, b, sizeof b) > 0; i++)
		;
}

static int greet_sense(void)
{
	char path[320], line[32];
	struct dirent *e;
	DIR *d = opendir("/sys/class/power_supply");
	int level = -1, charging = 0, wifi = 0, changed;
	while (d && (e = readdir(d))) {
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/scope", e->d_name);
		if (*e->d_name == '.' || (greet_line(path, line, sizeof line) && !strcmp(line, "Device")))
			continue;
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", e->d_name);
		if (!greet_line(path, line, sizeof line))
			continue;
		level = atoi(line) > 100 ? 100 : atoi(line);
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/status", e->d_name);
		charging |= greet_line(path, line, sizeof line) && !strcmp(line, "Charging");
	}
	if (d)
		closedir(d);
	d = opendir("/sys/class/net");
	while (d && (e = readdir(d))) {
		snprintf(path, sizeof path, "/sys/class/net/%s/wireless", e->d_name);
		if (*e->d_name == '.' || access(path, F_OK) < 0)
			continue;
		snprintf(path, sizeof path, "/sys/class/net/%s/operstate", e->d_name);
		wifi |= greet_line(path, line, sizeof line) && !strcmp(line, "up");
	}
	if (d)
		closedir(d);
	changed = level != greet.level || charging != greet.charging || wifi != greet.wifi;
	greet.level = level;
	greet.charging = charging;
	greet.wifi = wifi;
	return changed;
}

static void greet_status(void)
{
	static const float bolt[] = { 2.4f, -10, -5.8f, 1.6f, -0.4f, 1.6f, -2.4f, 10, 5.8f, -1.6f, 0.4f, -1.6f, 2.4f, -10 };
	char line[32];
	float x = greet.wide - 84;
	int i;
	if (greet.level >= 0) {
		snprintf(line, sizeof line, "%d %%", greet.level);
		x -= greet_wide(&greet.text, 17, line);
		greet_text(&greet.text, 17, x, 55, line, 232);
		x -= 50;
		greet_box(x, 41, 30, 15, 4, 2, 232, 1);
		greet_box(x + 31.5f, 45, 3, 7, 1.5f, 0, 232, 1);
		if (greet.level > 4)
			greet_box(x + 3.5f, 44.5f, 23 * greet.level / 100.0f, 8, 1.5f, 0, 232, 1);
		if (greet.charging) {
			greet_stroke(x + 15, 48.5f, bolt, 7, 4.5f, 28);
			for (i = 0; i < 6; i++) {
				ui_shape.x[i] = (x + 15 + bolt[2 * i]) * greet.k;
				ui_shape.y[i] = (48.5f + bolt[2 * i + 1]) * greet.k;
				ui_shape.on[i] = 1;
				ui_shape.end[i] = i == 5;
			}
			ui_shape.n = 6;
			ui_fill(&greet.c, shade(greet.s, 250), greet.fade);
		}
		x -= 12;
	}
	if (greet.wifi) {
		x -= 16;
		greet_arc(x, 56, 17, -2.36f, -0.78f, 2.4f, 232);
		greet_arc(x, 56, 10, -2.36f, -0.78f, 2.4f, 232);
		greet_box(x - 2.4f, 51.6f, 4.8f, 4.8f, 2.4f, 0, 232, 1);
	}
}

static void greet_face(float x, float y, float r, const char *name, int light)
{
	char c[5] = "";
	size_t n = 1;
	while (n < 4 && (name[n] & 0xc0) == 0x80)
		n++;
	memcpy(c, name, strnlen(name, n));
	if (*c >= 'a' && *c <= 'z')
		*c -= 32;
	greet_box(x - r, y - r, 2 * r, 2 * r, r, 0, light, 1);
	greet_text(&greet.bold, r * 0.94f, x - greet_wide(&greet.bold, r * 0.94f, c) / 2, y + r * 0.34f, c, 22);
}

static void greet_who(float x, float y, const char *user, int open, int dots, int note)
{
	static const float arrow[] = { -9, 0, 8, 0, 1, -7, 8, 0, 1, 7 };
	char name[96];
	struct passwd *pw = getpwnam(user);
	float shake = greet_step(MOVE_SHAKE), r;
	int i;
	snprintf(name, sizeof name, "%s", pw && pw->pw_gecos ? pw->pw_gecos : "");
	name[strcspn(name, ",")] = 0;
	if (!*name)
		snprintf(name, sizeof name, "%s", user);
	greet_face(x + 34, y, 34, name, 151);
	greet_text(&greet.bold, 27, x + 88, y - 4, name, 242);
	greet_text(&greet.text, 18, x + 88, y + 26, open ? greet.w->open : greet.w->ask, 176);
	x += shake < 1 ? 11 * (1 - shake) * sinf(shake * 18.85f) : 0;
	greet_box(x, y + 70, 420, 58, 29, 0, 13, 0.62f);
	greet_box(x, y + 70, 420, 58, 29, 1.6f, note == NOTE_WRONG ? 240 : 165, 0.75f);
	dots = dots > 16 ? 16 : dots;
	for (i = 0; i < dots; i++) {
		r = i + 1 < dots ? 5 : 1.5f + 3.5f * greet_ease(MOVE_DOT);
		greet_box(x + 34 + 20 * i - r, y + 99 - r, 2 * r, 2 * r, r, 0, 242, 1);
	}
	greet_box(x + 29 + 20 * dots + (dots ? 6 : 0), y + 86, 2, 26, 1, 0, 242, 1);
	greet_box(x + 368, y + 77, 44, 44, 22, 0, 200 + (int)(55 * greet.glow), 1);
	greet_stroke(x + 390, y + 99, arrow, 5, 2.6f, 22);
	if (note != NOTE_NONE)
		greet_text(&greet.text, 18, x + 4, y + 160, note == NOTE_WRONG ? greet.w->wrong : greet.w->caps, 235);
}
