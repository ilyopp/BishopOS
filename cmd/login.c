#include <account.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "../init/screen.h"

#define BACKDROP "/usr/share/backgrounds/bishop/backdrop"
#define SESSIONS "/usr/share/wayland-sessions"
#define LAST "/var/lib/login"
#define USERS 32
#define DESKTOPS 24
#define TERMINAL "none"

static char *env[16];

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
	unsigned int *px;
	unsigned char *glyphs;
	long gw, gh, scale;
	char fb[128];
	int up, vt;
} view;
static char users[USERS][64];
static struct {
	char name[48], exec[128];
} desktops[DESKTOPS];
static int nusers, ndesktops, user, desktop;
static struct termios cooked;
static char pass[256];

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

static int first_line(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	int ok = f && fgets(buf, size, f);
	if (f)
		fclose(f);
	buf[ok ? strcspn(buf, "\n") : 0] = 0;
	return *buf != 0;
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

static int font(void)
{
	struct {
		unsigned int op, flags, width, height, count;
		unsigned char *data;
	} f = { 1, 0, 32, 32, 512, NULL };
	if (!(view.glyphs = calloc(512, 128)))
		return -1;
	f.data = view.glyphs;
	if (ioctl(0, 0x4B72, &f) < 0 || f.width < 6 || f.width > 32 || f.height < 8 || f.height > 32)
		return -1;
	view.gw = f.width;
	view.gh = f.height;
	return 0;
}

static int look(void)
{
	first_line("/proc/fb", view.fb, sizeof view.fb);
	if (screen_open(&view.s) < 0)
		return -1;
	free(view.px);
	view.px = NULL;
	if (!(view.px = malloc(view.s.w * view.s.h * 4))) {
		close(view.s.fd);
		return -1;
	}
	view.scale = view.s.h / view.gh > 100 ? 2 : 1;
	view.up = 1;
	return 0;
}

static void text(long x, long y, const char *t, int light)
{
	unsigned int ink = shade(&view.s, light);
	long r, c, w = view.gw, z = view.scale, i, j;
	if (x < 0)
		return;
	for (; *t && x + w * z <= view.s.w; t++, x += w * z)
		for (r = 0; r < view.gh; r++)
			for (c = 0; c < w; c++) {
				const unsigned char *g = view.glyphs + (unsigned char)*t * 32 * ((w + 7) / 8);
				if (!(g[r * ((w + 7) / 8) + c / 8] & 128 >> c % 8))
					continue;
				for (j = 0; j < z; j++)
					for (i = 0; i < z; i++)
						if (y + r * z + j >= 0 && y + r * z + j < view.s.h)
							view.px[(y + r * z + j) * view.s.w + x + c * z + i] = ink;
			}
}

static void draw(int len, const char *note)
{
	long gw = view.gw * view.scale, row = view.gh * view.scale * 5 / 4, x = view.s.w / 9, y, i;
	int from = user > 7 ? user - 7 : 0, shown = nusers - from > 8 ? 8 : nusers - from;
	char line[128], host[65] = "bishop";
	unsigned char leds = 0;
	time_t now = time(NULL);
	struct tm *tm = localtime(&now);
	for (y = 0; y < view.s.h; y++)
		if (view.im.w)
			picture_line(&view.im, &view.s, y, view.px + y * view.s.w);
		else
			memset(view.px + y * view.s.w, 0, view.s.w * 4);
	gethostname(host, sizeof host - 1);
	y = (view.s.h - row * (shown + 8)) / 2;
	if (y < 0)
		y = 0;
	text(x, y, host, 250);
	if (tm && strftime(line, sizeof line, "%A %d %B, %H:%M", tm))
		text(x, y + row, line, 150);
	y += row * 3;
	for (i = from; i < from + shown; i++, y += row) {
		if (i == user)
			text(x - 2 * gw, y, ">", 250);
		text(x, y, users[i], i == user ? 250 : 130);
	}
	y += row;
	if (len > 40)
		len = 40;
	memset(line, '*', len);
	line[len] = '_';
	line[len + 1] = 0;
	text(x, y, "Password", 150);
	text(x + 10 * gw, y, line, 250);
	text(x, y + row, "Session", 150);
	text(x + 10 * gw, y + row, desktops[desktop].name, 250);
	if (!*note && ioctl(0, 0x4B64, &leds) == 0 && leds & 4)
		note = "Caps Lock is on";
	text(x, y + row * 3, note, 250);
	text(gw, view.s.h - row, "Up/Down user   Tab session   Enter log in   F1 text   F2 restart   F3 power off", 120);
	for (y = 0; y < view.s.h; y++)
		if (pwrite(view.s.fd, view.px + y * view.s.w, 4 * view.s.w, y * view.s.line) < 0)
			break;
	screen_show(&view.s);
}

static void leave(void)
{
	memset(pass, 0, sizeof pass);
	if (view.up)
		close(view.s.fd);
	view.up = 0;
	ioctl(0, 0x4B3A, 0);
	tcsetattr(0, TCSAFLUSH, &cooked);
	printf("\033[H\033[2J");
	fflush(stdout);
}

static void quit(int sig)
{
	memset(pass, 0, sizeof pass);
	ioctl(0, 0x4B3A, 0);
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
		return c ? 0 : 27;
	c = key(50);
	if (c == '[')
		return 256 + key(50);
	while (c >= '0' && c <= ';')
		c = key(50);
	return 512 + c;
}

static int graphical(char *name, size_t size)
{
	char last[256], *exec, want[128];
	const char *note = "";
	struct termios raw;
	size_t len = 0;
	static const int stops[] = { SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL };
	int mode, dirty = 1, here, c, dots = 0, i;
	long minute = -1;
	if (!isatty(0) || ioctl(0, 0x4B3B, &mode) < 0 || access("/etc/session", R_OK) < 0)
		return 0;
	ioctl(0, 0x4B3A, 0);
	find_users();
	find_desktops();
	first_line("/etc/session", want, sizeof want);
	add_desktop(want, want);
	add_desktop("Terminal", TERMINAL);
	if (!nusers || tcgetattr(0, &cooked) < 0 || font() < 0 || look() < 0)
		return 0;
	pick(NULL, want);
	if (first_line(LAST "/last", last, sizeof last) && (exec = strchr(last, ' '))) {
		*exec++ = 0;
		pick(last, exec);
	}
	picture_read(&view.im, BACKDROP);
	for (i = 0; i < (int)(sizeof stops / sizeof *stops); i++)
		signal(stops[i], quit);
	raw = cooked;
	raw.c_iflag &= ~(ICRNL | IXON);
	raw.c_lflag &= ~(ICANON | ECHO | ISIG);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	tcsetattr(0, TCSAFLUSH, &raw);
	ioctl(0, 0x4B3A, 1);
	here = view.vt = current_vt();
	for (;;) {
		char fb[128];
		long now = time(NULL) / 60;
		int vt = current_vt();
		first_line("/proc/fb", fb, sizeof fb);
		if (strcmp(fb, view.fb) || !view.up) {
			if (view.up)
				close(view.s.fd);
			view.up = 0;
			if (look() == 0)
				dirty = 1;
		}
		if (vt == view.vt && (vt != here || now != minute))
			dirty = 1;
		here = vt;
		minute = now;
		if (dirty && view.up && vt == view.vt)
			draw(dots, note);
		dirty = 0;
		if (!(c = key(500)))
			continue;
		if (c < 0) {
			leave();
			exit(1);
		}
		note = "";
		dirty = 1;
		if (c == 27 && (c = special()) != 27) {
			if (c == 512 + 'A' && user > 0)
				user--;
			else if (c == 512 + 'B' && user + 1 < nusers)
				user++;
			else if (c == 256 + 'A') {
				leave();
				return 0;
			} else if (c == 256 + 'B' || c == 256 + 'C') {
				leave();
				run(c == 256 + 'B' ? "/bin/reboot" : "/bin/poweroff");
				sleep(60);
				exit(1);
			}
			continue;
		}
		if (c == '\t')
			desktop = (desktop + 1) % ndesktops;
		else if (c == 27 || c == 21) {
			memset(pass, 0, sizeof pass);
			len = dots = 0;
		} else if (c == 8 || c == 127) {
			while (len && (pass[--len] & 0xc0) == 0x80)
				;
			dots -= dots > 0;
		} else if (c == '\r' || c == '\n') {
			int ok;
			if (!len && !account_open(users[user]))
				continue;
			pass[len] = 0;
			ok = getpwnam(users[user]) && (account_open(users[user]) || account_check(users[user], pass));
			memset(pass, 0, sizeof pass);
			len = dots = 0;
			if (ok) {
				snprintf(name, size, "%s", users[user]);
				remember();
				leave();
				return 1;
			}
			if (view.up)
				draw(0, "Wrong password");
			sleep(3);
			tcsetattr(0, TCSAFLUSH, &raw);
			note = "Wrong password";
		} else if (c >= 32 && len + 1 < sizeof pass) {
			pass[len++] = c;
			dots += (c & 0xc0) != 0x80;
		}
	}
}

int main(void)
{
	struct timespec pause = { 3, 0 };
	char name[64], arg0[64], rundir[32], *term = getenv("TERM"), *shell, *base;
	struct passwd *pw = NULL;
	struct stat st;
	int tries, n = 0, automatic, seen = 0;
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
	if (seen)
		put(&n, "BISHOP_SESSION", desktops[desktop].exec);
	env[n] = NULL;
	if (!seen || !strcmp(desktops[desktop].exec, TERMINAL))
		motd();
	base = strrchr(shell, '/');
	snprintf(arg0, sizeof arg0, "-%s", base ? base + 1 : shell);
	execve(shell, (char *[]){ arg0, NULL }, env);
	perror(shell);
	return 1;
}
