#include <stdlib.h>
#include "greet.h"

#define LOCK_SIZES 4

static struct picture lock_picture;
static struct screen lock_screen;
static struct {
	long w, h;
	unsigned int *px;
} lock_backs[LOCK_SIZES];

static int lock_setup(void)
{
	char path[512], line[16];
	const char *home = getenv("HOME");
	lock_screen.var[8] = 16;
	lock_screen.var[11] = 8;
	lock_screen.var[14] = 0;
	snprintf(path, sizeof path, "%s/.config/theme", home ? home : "");
	if (!getenv("BISHOP_THEME") && greet_line(path, line, sizeof line) && (!strcmp(line, "light") || !strcmp(line, "dark")))
		setenv("BISHOP_THEME", line, 1);
	picture_read(&lock_picture, greet_backdrop());
	greet_sense();
	greet_move(MOVE_IN);
	return greet_open();
}

static const unsigned int *lock_back(long w, long h)
{
	static int next;
	long y;
	int i;
	for (i = 0; i < LOCK_SIZES; i++)
		if (lock_backs[i].px && lock_backs[i].w == w && lock_backs[i].h == h)
			return lock_backs[i].px;
	i = next++ % LOCK_SIZES;
	free(lock_backs[i].px);
	lock_backs[i].w = w;
	lock_backs[i].h = h;
	if (!(lock_backs[i].px = calloc(w * h, 4)))
		return NULL;
	for (y = 0; lock_picture.w && y < h; y++)
		picture_line(&lock_picture, &lock_screen, y, lock_backs[i].px + y * w);
	return lock_backs[i].px;
}

static int lock_over(double w, double h, double x, double y)
{
	double k = h / 1080 < w / 1500 ? h / 1080 : w / 1500;
	if (w <= 0 || h <= 0)
		return 0;
	x = x / k - w / k * 0.103 - 390;
	y = y / k - (h / k - 1080) / 2 - 659;
	return x * x + y * y < 26 * 26;
}

static void lock_page(unsigned int *px, long w, long h, int dots, int ask, int note, int over, int open)
{
	static int asked, typed, wrong, hovered;
	const unsigned int *base;
	long i, size = w * h;
	struct passwd *pw;
	float x, y, p, in;
	lock_screen.w = w;
	lock_screen.h = h;
	if ((base = lock_back(w, h)))
		memcpy(px, base, size * 4);
	else
		memset(px, 0, size * 4);
	greet_size(&lock_screen, px);
	x = greet.wide * 0.103f;
	y = (greet.high - 1080) / 2;
	ask = !!ask;
	over = over && ask;
	if (ask != asked)
		greet_move(MOVE_ASK);
	if (dots > typed)
		greet_move(MOVE_DOT);
	if (note == NOTE_WRONG && !wrong)
		greet_move(MOVE_SHAKE);
	if (over != hovered)
		greet_move(MOVE_HOVER);
	asked = ask;
	typed = dots;
	wrong = note == NOTE_WRONG;
	hovered = over;
	p = ask ? greet_ease(MOVE_ASK) : 1 - greet_ease(MOVE_ASK);
	greet.fade = in = greet_ease(MOVE_IN);
	greet_status();
	greet_clock(x, y + 560 - 230 * p, 190 - 40 * p, 34 - 4 * p);
	greet.fade = in * (1 - p);
	if (p < 1)
		greet_text(&greet.text, 18, x + 4, greet.high - 60, "Press a key to unlock", greet.day ? 25 : 176);
	greet.fade = in * p;
	greet.glow = over ? greet_ease(MOVE_HOVER) : 1 - greet_ease(MOVE_HOVER);
	if (p > 0) {
		pw = getpwuid(getuid());
		greet_who(x, y + 560 + 16 * (1 - p), pw ? pw->pw_name : "?", open, dots, note);
	}
	greet_settle();
	for (i = 0; i < size; i++)
		px[i] |= 0xff000000;
}
