#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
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

static struct {
	struct canvas c;
	struct screen *s;
	struct font light, text, bold;
	const struct words *w;
	float k, wide, high;
} greet;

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
	greet.c.h = s->h;
	greet.k = s->h / 1080.0f < s->w / 1500.0f ? s->h / 1080.0f : s->w / 1500.0f;
	greet.wide = s->w / greet.k;
	greet.high = s->h / greet.k;
}

static float greet_text(const struct font *f, float size, float x, float y, const char *s, int light)
{
	return ui_text(&greet.c, f, size * greet.k, x * greet.k, y * greet.k, s, shade(greet.s, light), 1) / greet.k;
}

static float greet_wide(const struct font *f, float size, const char *s)
{
	return ui_text(NULL, f, size, 0, 0, s, 0, 0);
}

static void greet_box(float x, float y, float w, float h, float r, float line, int light, float alpha)
{
	float k = greet.k;
	ui_box(&greet.c, x * k, y * k, w * k, h * k, r * k, line * k, shade(greet.s, light), alpha);
}

static void greet_stroke(float x, float y, const float *p, int n, float width, int light)
{
	float q[16];
	int i;
	for (i = 0; i < 2 * n; i++)
		q[i] = (p[i] + (i & 1 ? y : x)) * greet.k;
	ui_stroke(&greet.c, q, n, width * greet.k, shade(greet.s, light), 1);
}

static void greet_arc(float x, float y, float r, float from, float to, float width, int light)
{
	float k = greet.k;
	ui_arc(&greet.c, x * k, y * k, r * k, from, to, width * k, shade(greet.s, light));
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

static void greet_status(void)
{
	char path[320], line[32];
	float x = greet.wide - 84;
	struct dirent *e;
	DIR *d = opendir("/sys/class/power_supply");
	int level = -1, wifi = 0;
	while (d && (e = readdir(d))) {
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/scope", e->d_name);
		if (*e->d_name == '.' || (greet_line(path, line, sizeof line) && !strcmp(line, "Device")))
			continue;
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", e->d_name);
		if (greet_line(path, line, sizeof line))
			level = atoi(line);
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
	if (level >= 0) {
		level = level > 100 ? 100 : level;
		snprintf(line, sizeof line, "%d %%", level);
		x -= greet_wide(&greet.text, 17, line);
		greet_text(&greet.text, 17, x, 55, line, 232);
		x -= 50;
		greet_box(x, 41, 30, 15, 4, 2, 232, 1);
		greet_box(x + 31.5f, 45, 3, 7, 1.5f, 0, 232, 1);
		if (level > 4)
			greet_box(x + 3.5f, 44.5f, 23 * level / 100.0f, 8, 1.5f, 0, 232, 1);
		x -= 12;
	}
	if (wifi) {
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
	int i;
	snprintf(name, sizeof name, "%s", pw && pw->pw_gecos ? pw->pw_gecos : "");
	name[strcspn(name, ",")] = 0;
	if (!*name)
		snprintf(name, sizeof name, "%s", user);
	greet_face(x + 34, y, 34, name, 151);
	greet_text(&greet.bold, 27, x + 88, y - 4, name, 242);
	greet_text(&greet.text, 18, x + 88, y + 26, open ? greet.w->open : greet.w->ask, 176);
	greet_box(x, y + 70, 420, 58, 29, 0, 13, 0.62f);
	greet_box(x, y + 70, 420, 58, 29, 1.6f, note == NOTE_WRONG ? 240 : 165, 0.75f);
	dots = dots > 16 ? 16 : dots;
	for (i = 0; i < dots; i++)
		greet_box(x + 29 + 20 * i, y + 94, 10, 10, 5, 0, 242, 1);
	greet_box(x + 29 + 20 * dots + (dots ? 6 : 0), y + 86, 2, 26, 1, 0, 242, 1);
	greet_box(x + 368, y + 77, 44, 44, 22, 0, 208, 1);
	greet_stroke(x + 390, y + 99, arrow, 5, 2.6f, 22);
	if (note != NOTE_NONE)
		greet_text(&greet.text, 18, x + 4, y + 160, note == NOTE_WRONG ? greet.w->wrong : greet.w->caps, 235);
}
