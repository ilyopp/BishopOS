#include <account.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <termios.h>
#include "../init/greet.h"
#include "../init/logind.h"

#define SESSIONS "/usr/share/wayland-sessions"
#define LAST "/var/lib/login"
#define USERS 32
#define DESKTOPS 24
#define TERMINAL "none"
#define CURSOR 40
#define KDSETMODE 0x4B3A
#define KDGETMODE 0x4B3B
#define KD_TEXT 0
#define KD_GRAPHICS 1

enum { KEY_F1 = 256, KEY_F2, KEY_F3, KEY_UP, KEY_DOWN, KEY_NONE, KEY_LIST, KEY_USER, KEY_DESKTOP = KEY_USER + USERS };

static char *env[24];

static void put(int *n, const char *k, const char *v)
{
	char *s = malloc(strlen(k) + strlen(v) + 2);
	if (!s)
		return;
	sprintf(s, "%s=%s", k, v);
	env[(*n)++] = s;
}

static int read_name(char *buf, size_t size)
{
	char host[65] = "bishop";
	size_t len = 0;
	int c;
	gethostname(host, sizeof host - 1);
	printf("\n%s login: ", host);
	fflush(stdout);
	while ((c = getchar()) != EOF && c != '\n')
		if (len + 1 < size)
			buf[len++] = c;
	buf[len] = 0;
	return c == EOF && !len ? -1 : 0;
}

static int autologin(char *buf, size_t size)
{
	struct stat st;
	FILE *f = fopen("/etc/autologin", "r");
	int ok = 0;
	if (!f)
		return 0;
	if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && !(st.st_mode & 022) && fgets(buf, size, f)) {
		buf[strcspn(buf, "\n")] = 0;
		ok = account_name_ok(buf) && getpwnam(buf);
	}
	fclose(f);
	return ok;
}

static void motd(void)
{
	char line[512];
	FILE *f = fopen("/etc/motd", "r");
	if (!f)
		return;
	while (fgets(line, sizeof line, f))
		fputs(line, stdout);
	fclose(f);
}

static struct {
	struct screen s;
	struct picture im;
	unsigned int *px, *base;
	char fb[128];
	int up, vt, mouse, power, links, seen, held, list, fading, news, fresh, over, was;
	float x, y, from, to;
} view;
static struct {
	float x, y, w, h;
	int code;
} spots[USERS + DESKTOPS + 8];
static int nspots;
static char users[USERS][64];
static struct {
	char name[48], exec[128];
} desktops[DESKTOPS];
static int nusers, ndesktops, user, desktop;
static struct termios cooked, typing;
static char pass[256];
static size_t typed;
static int dots;

static int by_name(const void *a, const void *b)
{
	return strcmp(a, b);
}

static void find_users(void)
{
	char line[512];
	FILE *f = fopen("/etc/passwd", "r");
	if (!f)
		return;
	while (nusers < USERS && fgets(line, sizeof line, f)) {
		char *c = strchr(line, ':'), *id = c ? strchr(c + 1, ':') : NULL;
		unsigned long uid = id ? strtoul(id + 1, NULL, 10) : 0;
		char *shell = strrchr(line, ':');
		if (uid < 1000 || uid >= 65534 || strstr(shell, "/nologin") || strstr(shell, "/false"))
			continue;
		*c = 0;
		if (account_name_ok(line) && strlen(line) < sizeof users[0])
			strcpy(users[nusers++], line);
	}
	fclose(f);
}

static void add_desktop(const char *name, const char *exec)
{
	int i;
	if (!*name || !*exec || ndesktops == DESKTOPS)
		return;
	for (i = 0; i < ndesktops; i++)
		if (!strcmp(desktops[i].exec, exec))
			return;
	snprintf(desktops[ndesktops].name, sizeof desktops[0].name, "%s", name);
	snprintf(desktops[ndesktops++].exec, sizeof desktops[0].exec, "%s", exec);
}

static void find_desktops(void)
{
	char path[320], line[512], name[48], exec[128];
	struct dirent *e;
	DIR *d = opendir(SESSIONS);
	while (d && (e = readdir(d))) {
		size_t len = strlen(e->d_name);
		int hidden = 0, part = 0;
		FILE *f;
		if (len < 9 || strcmp(e->d_name + len - 8, ".desktop"))
			continue;
		snprintf(path, sizeof path, SESSIONS "/%s", e->d_name);
		if (!(f = fopen(path, "r")))
			continue;
		*name = *exec = 0;
		while (fgets(line, sizeof line, f)) {
			line[strcspn(line, "\n")] = 0;
			if (*line == '[')
				part = !strcmp(line, "[Desktop Entry]");
			else if (part && !strncmp(line, "Name=", 5))
				snprintf(name, sizeof name, "%s", line + 5);
			else if (part && !strncmp(line, "Exec=", 5)) {
				line[strcspn(line, "%")] = 0;
				snprintf(exec, sizeof exec, "%s", line + 5);
			} else if (part && (!strcmp(line, "Hidden=true") || !strcmp(line, "NoDisplay=true")))
				hidden = 1;
		}
		fclose(f);
		if (!hidden)
			add_desktop(name, exec);
	}
	if (d)
		closedir(d);
	qsort(desktops, ndesktops, sizeof desktops[0], by_name);
}

static int runs(const char *command)
{
	static const char *const dirs[] = { "", "/bin/", "/usr/bin/", "/var/lib/bpk/bin/" };
	char path[192];
	int i, n = strcspn(command, " ");
	for (i = *command != '/'; n && i < (*command == '/' ? 1 : 4); i++) {
		snprintf(path, sizeof path, "%s%.*s", dirs[i], n, command);
		if (access(path, X_OK) == 0)
			return 1;
	}
	return 0;
}

static void usual(char *want, size_t size)
{
	find_desktops();
	if (greet_line("/etc/session", want, size) && (!strcmp(want, TERMINAL) || runs(want)))
		return;
	snprintf(want, size, "%s", ndesktops ? desktops[0].exec : TERMINAL);
}

static void pick(const char *who, const char *exec)
{
	int i;
	for (i = 0; who && i < nusers; i++)
		if (!strcmp(users[i], who))
			user = i;
	for (i = 0; exec && i < ndesktops; i++)
		if (!strcmp(desktops[i].exec, exec))
			desktop = i;
}

static void remember(void)
{
	FILE *f;
	mkdir(LAST, 0700);
	if ((f = fopen(LAST "/last", "w"))) {
		fprintf(f, "%s %s\n", users[user], desktops[desktop].exec);
		fclose(f);
	}
}

static int current_vt(void)
{
	unsigned short st[3];
	return ioctl(0, 0x5603, st) == 0 ? st[0] : -1;
}

static int look(void)
{
	long y, size;
	greet_line("/proc/fb", view.fb, sizeof view.fb);
	if (screen_open(&view.s) < 0)
		return -1;
	size = view.s.w * view.s.h;
	free(view.px);
	free(view.base);
	view.px = malloc(size * 4);
	view.base = calloc(size, 4);
	if (!view.px || !view.base) {
		close(view.s.fd);
		return -1;
	}
	for (y = 0; view.im.w && y < view.s.h; y++)
		picture_line(&view.im, &view.s, y, view.base + y * view.s.w);
	greet_size(&view.s, view.px);
	view.x = view.x < view.s.w ? view.x : view.s.w - 1;
	view.y = view.y < view.s.h ? view.y : view.s.h - 1;
	view.up = view.fresh = 1;
	return 0;
}

static void show(float left, float top, float wide, float high)
{
	static const float arrow[] = { 1, 1, 1, 18, 5, 14.2f, 7.8f, 20.6f, 10.6f, 19.4f, 7.9f, 13.2f, 13.4f, 13.2f, 1, 1 };
	static unsigned int under[4 * CURSOR * CURSOR];
	long x = left < 0 ? 0 : (long)left, y = top < 0 ? 0 : (long)top, w = (long)(left + wide) + 1, h = (long)(top + high) + 1;
	long cx = (long)view.x, cy = (long)view.y, i, n = view.s.w - cx < 2 * CURSOR ? view.s.w - cx : 2 * CURSOR;
	w = (w > view.s.w ? view.s.w : w) - x;
	h = h > view.s.h ? view.s.h : h;
	if (view.seen) {
		float p[16], k = greet.k < 0.8f ? 0.8f : greet.k > 1.8f ? 1.8f : greet.k;
		for (i = 0; i < 2 * CURSOR && cy + i < view.s.h; i++)
			memcpy(under + 2 * CURSOR * i, view.px + (cy + i) * view.s.w + cx, n * 4);
		for (i = 0; i < 16; i++)
			p[i] = arrow[i] * k + (i & 1 ? view.y : view.x);
		ui_stroke(&greet.c, p, 8, 2.6f * k, shade(&view.s, 12), 1);
		for (i = 0; i < 7; i++) {
			ui_shape.x[i] = p[2 * i];
			ui_shape.y[i] = p[2 * i + 1];
			ui_shape.on[i] = 1;
			ui_shape.end[i] = i == 6;
		}
		ui_shape.n = 7;
		ui_fill(&greet.c, shade(&view.s, 245), 1);
	}
	if (4 * (x + w) == view.s.line && h - y > 1)
		pwrite(view.s.fd, view.px + y * view.s.w, (h - y) * view.s.line, y * view.s.line);
	else
		for (i = y; w > 0 && i < h; i++)
			if (pwrite(view.s.fd, view.px + i * view.s.w + x, 4 * w, i * view.s.line + 4 * x) < 0)
				break;
	for (i = 0; view.seen && i < 2 * CURSOR && cy + i < view.s.h; i++)
		memcpy(view.px + (cy + i) * view.s.w + cx, under + 2 * CURSOR * i, n * 4);
}

static void spot(float x, float y, float w, float h, int code)
{
	if (nspots == sizeof spots / sizeof *spots)
		return;
	spots[nspots].x = x * greet.k;
	spots[nspots].y = y * greet.k;
	spots[nspots].w = w * greet.k;
	spots[nspots].h = h * greet.k;
	spots[nspots++].code = code;
}

static void rows(float from, float to)
{
	view.from = from < view.from ? from : view.from;
	view.to = to > view.to ? to : view.to;
}

static void moving(void)
{
	float y = (greet.high - 1080) / 2, k = greet.k;
	int i;
	view.from = 1e9f;
	view.to = 0;
	if (greet.began[MOVE_DOT] || greet.began[MOVE_SHAKE])
		rows((y + 618) * k, (y + 700) * k);
	if (greet.began[MOVE_USER])
		rows((y + 515) * k, (y + 840) * k);
	if (greet.began[MOVE_LIST])
		rows((greet.high - 130 - 44 * ndesktops) * k, (greet.high - 40) * k);
	for (i = 0; greet.began[MOVE_HOVER] && i < nspots; i++)
		if (spots[i].code == view.over || spots[i].code == view.was)
			rows(spots[i].y - 3 * k, spots[i].y + spots[i].h + 3 * k);
}

static int hover(void)
{
	int i, over = KEY_NONE, all;
	for (i = 0; view.seen && i < nspots; i++)
		if (view.x >= spots[i].x && view.x < spots[i].x + spots[i].w && view.y >= spots[i].y && view.y < spots[i].y + spots[i].h)
			over = spots[i].code;
	if (over == view.over)
		return 0;
	all = greet.began[MOVE_HOVER] != 0;
	view.was = view.over;
	view.over = over;
	greet_move(MOVE_HOVER);
	return all;
}

static float glow(int code)
{
	return code == view.over ? greet_ease(MOVE_HOVER) : code == view.was ? 1 - greet_ease(MOVE_HOVER) : 0;
}

static void draw(int len, int note, int full)
{
	static const float tip[] = { 9, -11, 9, -4.5f, 2.5f, -4.5f }, stem[] = { 0, -11, 0, -2 };
	float x = greet.wide * 0.103f, y = (greet.high - 1080) / 2, end = greet.high - 90, right = greet.wide - 94, w, p, g;
	char map[32];
	unsigned char leds = 0;
	int i, open = account_open(users[user]);
	full |= view.fading;
	greet.fade = greet_ease(MOVE_IN);
	view.fading = greet.fade < 1;
	full |= view.fading;
	greet.c.from = full || view.from < 0 ? 0 : (long)view.from;
	greet.c.to = full || view.to > view.s.h ? view.s.h : (long)view.to;
	if (greet.c.from >= greet.c.to) {
		greet.c.from = 0;
		greet.c.to = view.s.h;
		return;
	}
	memcpy(view.px + greet.c.from * view.s.w, view.base + greet.c.from * view.s.w, view.s.w * (greet.c.to - greet.c.from) * 4);
	nspots = 0;
	if (!note && ioctl(0, 0x4B64, &leds) == 0 && leds & 4)
		note = NOTE_CAPS;
	greet_status();
	greet_clock(x, y + 330, 150, 30);
	p = greet_ease(MOVE_USER);
	g = greet.fade;
	greet.fade = g * p;
	greet.glow = glow('\r');
	greet_who(x + 14 * (1 - p), y + 560, users[user], open, len, note);
	greet.fade = g;
	spot(x + 360, y + 630, 60, 58, '\r');
	for (i = 0, w = x + 26; nusers > 1 && i < nusers && w + 26 < greet.wide - 60; i++) {
		if (i == user)
			continue;
		greet_face(w, y + 778, 24, users[i], (greet.day ? 170 : 105) + (int)(75 * glow(KEY_USER + i)));
		greet_text(&greet.text, 15, w - greet_wide(&greet.text, 15, users[i]) / 2, y + 826, users[i], 190 + (int)(55 * glow(KEY_USER + i)));
		spot(w - 26, y + 750, 52, 84, KEY_USER + i);
		w += 92;
	}
	w = greet_wide(&greet.text, 18, desktops[desktop].name) + 78;
	p = view.list ? greet_ease(MOVE_LIST) : 1 - greet_ease(MOVE_LIST);
	greet_glass(x, end, w, 44, 22, 0.09f + 0.10f * glow(KEY_LIST));
	greet_text(&greet.text, 18, x + 24, end + 28, desktops[desktop].name, 236);
	{
		float turn = 1 - 2 * p, down[] = { -6, -3 * turn, 0, 3 * turn, 6, -3 * turn };
		greet_stroke(x + w - 27, end + 22, down, 3, 2.2f, 230);
	}
	spot(x, end, w, 44, KEY_LIST);
	if (greet_line("/etc/keymap", map, sizeof map)) {
		map[2] = 0;
		for (i = 0; i < 2; i++)
			map[i] -= map[i] >= 'a' && map[i] <= 'z' ? 32 : 0;
		greet_text(&greet.text, 18, x + w + 24, end + 28, map, greet.day ? 25 : 190);
	}
	greet_glass(right - 86, end - 2, 48, 48, 24, 0.09f + 0.13f * glow(KEY_F2));
	greet_arc(right - 62, end + 22, 9.5f, 0.6f, 5.76f, 2.4f, 230);
	greet_stroke(right - 62, end + 22, tip, 3, 2.4f, 230);
	spot(right - 86, end - 2, 48, 48, KEY_F2);
	greet_glass(right - 24, end - 2, 48, 48, 24, 0.09f + 0.13f * glow(KEY_F3));
	greet_arc(right, end + 23, 9.5f, -0.85f, 3.99f, 2.4f, 230);
	greet_stroke(right, end + 22, stem, 2, 2.4f, 230);
	spot(right - 24, end - 2, 48, 48, KEY_F3);
	if (p > 0) {
		float most = 160, top = end - 20 - 44 * ndesktops + 12 * (1 - p);
		greet.fade = g * p;
		for (i = 0; i < ndesktops; i++)
			if ((w = greet_wide(&greet.text, 18, desktops[i].name) + 48) > most)
				most = w;
		greet_box(x, top, most, 44 * ndesktops + 10, 20, 0, 34, 0.97f);
		for (i = 0; i < ndesktops; i++) {
			if (i == desktop)
				greet_box(x + 6, top + 6 + 44 * i, most - 12, 42, 15, 0, 255, 0.11f);
			else if (glow(KEY_DESKTOP + i) > 0)
				greet_box(x + 6, top + 6 + 44 * i, most - 12, 42, 15, 0, 255, 0.07f * glow(KEY_DESKTOP + i));
			greet_text(&greet.text, 18, x + 24, top + 34 + 44 * i, desktops[i].name, i == desktop ? 245 : 200);
			if (view.list)
				spot(x, top + 5 + 44 * i, most, 44, KEY_DESKTOP + i);
		}
		greet.fade = g;
	}
	show(0, greet.c.from, view.s.w, greet.c.to - greet.c.from);
	greet.c.from = 0;
	greet.c.to = view.s.h;
	if (view.fresh) {
		screen_show(&view.s);
		if (view.fading)
			greet_move(MOVE_IN);
	}
	view.fresh = 0;
}

static int moved(void)
{
	unsigned char b[3 * 64];
	float x = view.x, y = view.y;
	long n = read(view.mouse, b, sizeof b), i;
	int code = KEY_NONE, active = current_vt() == view.vt;
	for (i = 0; i + 2 < n; i += 3) {
		long dx = b[i + 1] - ((b[i] << 4) & 256), dy = b[i + 2] - ((b[i] << 3) & 256);
		if (!(b[i] & 8)) {
			i -= 2;
			continue;
		}
		if (active && b[i] & 1 && !view.held) {
			view.news |= 2 * hover();
			code = view.over != KEY_NONE ? view.over : view.list ? KEY_LIST : KEY_NONE;
		}
		view.held = b[i] & 1;
		view.x += dx * 1.4f;
		view.y -= dy * 1.4f;
		view.x = view.x < 0 ? 0 : view.x > view.s.w - 1 ? view.s.w - 1 : view.x;
		view.y = view.y < 0 ? 0 : view.y > view.s.h - 1 ? view.s.h - 1 : view.y;
	}
	if (active && view.up && (x != view.x || y != view.y)) {
		show(x, y, CURSOR, CURSOR);
		view.seen = 1;
		show(view.x, view.y, CURSOR, CURSOR);
		view.news |= 2 * hover();
	}
	return code;
}

static void leave(void)
{
	memset(pass, 0, sizeof pass);
	if (view.up)
		close(view.s.fd);
	if (view.mouse >= 0)
		close(view.mouse);
	if (view.power >= 0)
		close(view.power);
	if (view.links >= 0)
		close(view.links);
	view.up = 0;
	ioctl(0, KDSETMODE, KD_TEXT);
	tcsetattr(0, TCSAFLUSH, &cooked);
	printf("\033[H\033[2J");
	fflush(stdout);
}

static void quit(int sig)
{
	memset(pass, 0, sizeof pass);
	ioctl(0, KDSETMODE, KD_TEXT);
	tcsetattr(0, TCSAFLUSH, &cooked);
	_exit(128 + sig);
}

static void run(char *cmd)
{
	pid_t pid = fork();
	if (!pid) {
		execvp(cmd, (char *[]){ cmd, NULL });
		_exit(127);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static int key(int wait)
{
	struct pollfd p = { 0, POLLIN, 0 };
	unsigned char c;
	if (poll(&p, 1, wait) <= 0)
		return 0;
	return read(0, &c, 1) == 1 ? c : -1;
}

static int special(void)
{
	int c = key(50);
	if (c != '[')
		return c ? KEY_NONE : 27;
	c = key(50);
	if (c == '[') {
		c = key(50);
		return c >= 'A' && c <= 'C' ? KEY_F1 + c - 'A' : KEY_NONE;
	}
	while (c >= '0' && c <= ';')
		c = key(50);
	return c == 'A' ? KEY_UP : c == 'B' ? KEY_DOWN : KEY_NONE;
}

static int event(int wait)
{
	struct pollfd p[4] = { { 0, POLLIN, 0 }, { view.mouse, POLLIN, 0 }, { view.power, POLLIN, 0 }, { view.links, POLLIN, 0 } };
	int c, i;
	if (poll(p, 4, wait) <= 0)
		return KEY_NONE;
	for (i = 2; i < 4; i++)
		if (p[i].revents) {
			greet_drain(p[i].fd);
			view.news |= 1;
		}
	if (p[0].revents)
		return (c = key(0)) == 27 ? special() : c ? c : KEY_NONE;
	if (p[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
		close(view.mouse);
		view.mouse = -1;
		return KEY_NONE;
	}
	return p[1].revents ? moved() : KEY_NONE;
}

static int open_screen(void)
{
	static const int stops[] = { SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL };
	char last[256], *exec, want[128];
	int mode;
	size_t i;
	if (!isatty(0) || ioctl(0, KDGETMODE, &mode) < 0 || access("/etc/session", R_OK) < 0)
		return -1;
	ioctl(0, KDSETMODE, KD_TEXT);
	find_users();
	usual(want, sizeof want);
	if (strcmp(want, TERMINAL))
		add_desktop(want, want);
	add_desktop("Terminal", TERMINAL);
	if (!nusers || tcgetattr(0, &cooked) < 0 || greet_open() < 0)
		return -1;
	pick(NULL, want);
	if (greet_line(LAST "/last", last, sizeof last) && (exec = strchr(last, ' '))) {
		*exec++ = 0;
		pick(last, exec);
	}
	picture_read(&view.im, greet_backdrop());
	if (look() < 0)
		return -1;
	view.x = view.s.w / 2;
	view.y = view.s.h / 2;
	view.mouse = open("/dev/input/mice", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	view.power = greet_power();
	view.links = greet_links();
	for (i = 0; i < sizeof stops / sizeof *stops; i++)
		signal(stops[i], quit);
	typing = cooked;
	typing.c_iflag &= ~(ICRNL | IXON);
	typing.c_lflag &= ~(ICANON | ECHO | ISIG);
	typing.c_cc[VMIN] = 1;
	typing.c_cc[VTIME] = 0;
	tcsetattr(0, TCSAFLUSH, &typing);
	ioctl(0, KDSETMODE, KD_GRAPHICS);
	view.vt = current_vt();
	view.over = view.was = KEY_NONE;
	greet_move(MOVE_IN);
	return 0;
}

static void clear_pass(void)
{
	memset(pass, 0, sizeof pass);
	typed = dots = 0;
}

static int follow_screen(void)
{
	static long minute = -1;
	static int here = -1;
	char fb[128];
	long now = time(NULL) / 60;
	int vt = current_vt(), changed = 0;
	greet_line("/proc/fb", fb, sizeof fb);
	if (strcmp(fb, view.fb) || !view.up) {
		if (view.up)
			close(view.s.fd);
		view.up = 0;
		changed = look() == 0;
	}
	if (here < 0)
		here = view.vt;
	if (vt == view.vt && (vt != here || now != minute))
		changed = 1;
	view.fresh |= vt != here;
	here = vt;
	minute = now;
	return changed;
}

static int follow_status(void)
{
	static long sensed, busy;
	int changed = view.news & 2;
	if (view.news & 1)
		busy = greet_now() + 5000;
	if (view.news & 1 || greet_now() > sensed) {
		changed |= greet_sense();
		sensed = greet_now() + (greet_now() < busy ? 1000 : 30000);
	}
	view.news = 0;
	return changed;
}

static void refresh(int note, int full)
{
	moving();
	if ((greet_busy() || full) && view.up && current_vt() == view.vt)
		draw(dots, note, full);
	greet_settle();
}

static void power_off(char *command)
{
	leave();
	run(command);
	sleep(60);
	exit(1);
}

static void choose(int c)
{
	int before = user;
	if (c == KEY_UP)
		user -= user > 0;
	else if (c == KEY_DOWN)
		user += user + 1 < nusers;
	else if (c >= KEY_DESKTOP)
		desktop = c - KEY_DESKTOP;
	else if (c >= KEY_USER)
		user = c - KEY_USER;
	if (user != before)
		greet_move(MOVE_USER);
}

static int password_ok(void)
{
	int ok;
	pass[typed] = 0;
	ok = getpwnam(users[user]) && (account_open(users[user]) || account_check(users[user], pass));
	clear_pass();
	return ok;
}

static void show_wrong(void)
{
	long until = greet_now() + 3000;
	char drop[256];
	int full = 1;
	greet_move(MOVE_SHAKE);
	while (greet_now() < until) {
		refresh(NOTE_WRONG, full);
		full = 0;
		poll(NULL, 0, greet_busy() ? 12 : 100);
	}
	tcsetattr(0, TCSAFLUSH, &typing);
	while (view.mouse >= 0 && read(view.mouse, drop, sizeof drop) > 0)
		;
}

static void edit_pass(int c)
{
	if (c == 8 || c == 127) {
		while (typed && (pass[--typed] & 0xc0) == 0x80)
			;
		dots -= dots > 0;
	} else if (c >= 32 && c < 256 && typed + 1 < sizeof pass) {
		pass[typed++] = c;
		if ((c & 0xc0) != 0x80) {
			dots++;
			greet_move(MOVE_DOT);
		}
	}
}

static int graphical(char *name, size_t size)
{
	int dirty = 1, note = NOTE_NONE, c;
	if (open_screen() < 0)
		return 0;
	for (;;) {
		dirty |= follow_screen();
		dirty |= follow_status();
		refresh(note, dirty);
		dirty = hover();
		if ((c = event(greet_busy() ? 12 : 500)) == KEY_NONE)
			continue;
		if (c < 0) {
			leave();
			exit(1);
		}
		note = NOTE_NONE;
		dirty = 1;
		if (c == KEY_LIST || view.list)
			greet_move(MOVE_LIST);
		view.list = c == KEY_LIST && !view.list;
		if (c == KEY_LIST)
			continue;
		if (c == KEY_F1) {
			leave();
			return 0;
		}
		if (c == KEY_F2 || c == KEY_F3)
			power_off(c == KEY_F2 ? "/bin/reboot" : "/bin/poweroff");
		choose(c);
		if ((c >= KEY_USER && c < KEY_DESKTOP) || c == KEY_UP || c == KEY_DOWN || c == 27 || c == 21) {
			clear_pass();
		} else if (c == '\t') {
			desktop = (desktop + 1) % ndesktops;
		} else if (c != '\r' && c != '\n') {
			edit_pass(c);
		} else if (typed || account_open(users[user])) {
			if (password_ok()) {
				snprintf(name, size, "%s", users[user]);
				remember();
				leave();
				return 1;
			}
			show_wrong();
			note = NOTE_WRONG;
		}
	}
}

static void attend(int held)
{
	pid_t pid;
	int status = 0;
	signal(SIGHUP, SIG_IGN);
	ioctl(0, TIOCNOTTY, 0);
	pid = fork();
	if (pid == 0) {
		close(held);
		setsid();
		ioctl(0, TIOCSCTTY, 1);
		signal(SIGHUP, SIG_DFL);
		return;
	}
	if (pid < 0) {
		perror("login: fork");
		exit(1);
	}
	signal(SIGINT, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);
	close(0);
	close(1);
	close(2);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	close(held);
	exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}

int main(void)
{
	struct timespec pause = { 3, 0 };
	char name[64], arg0[64], line[64], rundir[32], id[64], vt[12] = "", want[128] = "", *term = getenv("TERM"), *shell, *base, *tty;
	struct passwd *pw = NULL;
	struct stat st;
	int i, tries, n = 0, automatic, seen = 0, held, graphic;
	unsigned dev;
	account_sane();
	automatic = autologin(name, sizeof name);
	if (automatic && access("/etc/session", R_OK) == 0 && strcmp(name, "root")) {
		mkdir("/run/login", 0700);
		snprintf(rundir, sizeof rundir, "/run/login/%lx", fstat(0, &st) == 0 ? (unsigned long)st.st_rdev : 0);
		automatic = mkdir(rundir, 0700) == 0;
	}
	if (!automatic)
		seen = graphical(name, sizeof name);
	for (tries = 0; !automatic && !seen && tries < 3; tries++) {
		int ok;
		if (read_name(name, sizeof name) < 0)
			return 1;
		if (!*name) {
			tries--;
			continue;
		}
		pw = account_name_ok(name) ? getpwnam(name) : NULL;
		if (pw && account_open(name))
			ok = 1;
		else {
			if (account_ask("Password: ", pass, sizeof pass) < 0)
				return 1;
			ok = pw && account_check(name, pass);
			memset(pass, 0, sizeof pass);
		}
		if (ok)
			break;
		nanosleep(&pause, NULL);
		printf("Login incorrect\n");
		pw = NULL;
	}
	if (!pw && !automatic && !seen)
		return 1;
	if (account_open(name) && !automatic)
		printf("%s has no password yet: set one with passwd\n", name);
	pw = getpwnam(name);
	if (!pw)
		return 1;
	shell = *pw->pw_shell ? pw->pw_shell : "/bin/sh";
	if (fchown(0, pw->pw_uid, 5) == 0)
		fchmod(0, 0620);
	if (seen)
		snprintf(want, sizeof want, "%s", desktops[desktop].exec);
	else if (automatic && access("/etc/session", R_OK) == 0)
		usual(want, sizeof want);
	i = readlink("/proc/self/fd/0", line, sizeof line - 1);
	line[i < 0 ? 0 : i] = 0;
	tty = strncmp(line, "/dev/", 5) ? "" : line + 5;
	if (ioctl(0, TIOCGDEV, &dev) == 0 && dev >> 8 == 4 && (dev & 255) > 0 && (dev & 255) < 64) {
		snprintf(vt, sizeof vt, "%u", dev & 255);
		snprintf(line, sizeof line, "tty%s", vt);
		tty = line;
	}
	graphic = *vt && *want && strcmp(want, TERMINAL);
	held = logind_open(pw->pw_uid, graphic ? "wayland" : "tty", "", tty, atoi(vt), id, sizeof id);
	if (held >= 0) {
		attend(held);
		put(&n, "XDG_SESSION_ID", id);
		put(&n, "XDG_SESSION_CLASS", "user");
		put(&n, "XDG_SESSION_TYPE", graphic ? "wayland" : "tty");
		if (*vt) {
			put(&n, "XDG_SEAT", "seat0");
			put(&n, "XDG_VTNR", vt);
		}
	} else if (logind_wanted())
		fprintf(stderr, "login: this session is not tracked by elogind\n");
	snprintf(rundir, sizeof rundir, "/run/user/%u", (unsigned)pw->pw_uid);
	mkdir("/run/user", 0755);
	mkdir(rundir, 0700);
	if (lstat(rundir, &st) == 0 && S_ISDIR(st.st_mode) && chown(rundir, pw->pw_uid, pw->pw_gid) == 0 && chmod(rundir, 0700) == 0)
		put(&n, "XDG_RUNTIME_DIR", rundir);
	if (account_become(pw) < 0) {
		fprintf(stderr, "login: cannot become %s\n", name);
		return 1;
	}
	if (chdir(pw->pw_dir) < 0) {
		fprintf(stderr, "login: no home directory %s, starting in /\n", pw->pw_dir);
		chdir("/");
		put(&n, "HOME", "/");
	} else
		put(&n, "HOME", pw->pw_dir);
	put(&n, "USER", pw->pw_name);
	put(&n, "LOGNAME", pw->pw_name);
	put(&n, "SHELL", shell);
	put(&n, "PATH", pw->pw_uid ? "/bin:/usr/bin:/var/lib/bpk/bin" : "/bin:/sbin:/usr/bin:/usr/sbin:/var/lib/bpk/bin");
	if (term)
		put(&n, "TERM", term);
	put(&n, "LANG", "C.UTF-8");
	if (*want)
		put(&n, "BISHOP_SESSION", want);
	env[n] = NULL;
	if (!seen || !strcmp(desktops[desktop].exec, TERMINAL))
		motd();
	base = strrchr(shell, '/');
	snprintf(arg0, sizeof arg0, "-%s", base ? base + 1 : shell);
	execve(shell, (char *[]){ arg0, NULL }, env);
	perror(shell);
	return 1;
}
