#include <account.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define REPO "/var/cache/bpk"
#define DESKTOP "/desktop"
#define T "/mnt/bishop"
#define LOG "/tmp/bishop-install.log"
#define MAXU 8
#define MAXP 8

enum { K_UP = 1000, K_DOWN, K_PGUP, K_PGDN, K_HOME, K_END, K_ESC };
enum { L_WHOLE, L_HOME, L_CUSTOM, L_FREE };
enum { S_NONE, S_FILE, S_PART };
enum { D_NONE, D_KDE, D_HYPRLAND, D_SWAY_BISHOP, D_SWAY, D_HYPRLAND_BISHOP, D_GNOME };

static const char *const base_pkgs = "filesystem libc bsh utils bpk init ca-certificates bpk-keys tzdata linux";
static const struct extra {
	const char *name, *what;
} extras[] = {
	{ "bedit", "text editor" },
	{ "make", "build tool" },
	{ "tcc", "C compiler" },
	{ "bishop-src", "the source code of Bishop" },
	{ "firmware", "firmware for Wi-Fi, Bluetooth and graphics cards" },
};
static const struct desk {
	const char *name, *what, *package;
	int mib;
} desks[] = {
	{ "none", "None: the text console", "", 4096 },
	{ "KDE Plasma", "KDE Plasma: windows, menus and a settings panel, with Firefox", "plasma", 12288 },
	{ "Hyprland", "Hyprland: tiling windows with animations, as its makers ship it, with Firefox", "hyprland", 8192 },
	{ "Sway, Bishop style", "Sway, Bishop style: the same with Bishop's look, shortcuts and lock screen", "bishop-sway", 8192 },
	{ "Sway", "Sway: light, tiling windows, as its makers ship it, with Firefox", "sway", 8192 },
	{ "Hyprland, Bishop style", "Hyprland, Bishop style: the same with Bishop's look, shortcuts and bar", "bishop-hyprland", 8192 },
	{ "GNOME", "GNOME: one panel, workspaces and a settings program, with Firefox", "gnome", 12288 },
};
#define NEXTRA (int)(sizeof extras / sizeof *extras)
#define NDESK (int)(sizeof desks / sizeof *desks)

struct user {
	char name[33], hash[200];
	int admin;
};

static struct config {
	char keymap[32], disk[64], esp[64], host[64], roothash[200], tz[64], iface[32], addr[64], gw[64], dns[64];
	char more[256], kopts[256], autologin[33], motd[256];
	int layout, swap, net, entry, desktops, light, nusers, nparts, extra[NEXTRA];
	long rootgib, swapmib;
	struct user users[MAXU];
	struct {
		char role[8];
		long mib;
	} parts[MAXP];
} c;

static struct termios saved;
static int raw_on, eof, rows = 24, cols = 80;

static void raw(int on)
{
	struct termios t;
	struct winsize ws;
	if (on == raw_on)
		return;
	if (on) {
		tcgetattr(0, &saved);
		t = saved;
		t.c_lflag &= ~(ICANON | ECHO | ISIG);
		t.c_iflag &= ~(IXON | ICRNL);
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		tcsetattr(0, TCSANOW, &t);
		printf("\033[?25l");
		if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 10 && ws.ws_col > 40) {
			rows = ws.ws_row;
			cols = ws.ws_col;
		}
	} else {
		tcsetattr(0, TCSANOW, &saved);
		printf("\033[?25h\033[0m\033[H\033[2J");
	}
	fflush(stdout);
	raw_on = on;
}

static void on_signal(int sig)
{
	(void)sig;
	if (raw_on)
		tcsetattr(0, TCSANOW, &saved);
	umount("/mnt/bishop/dev");
	umount("/mnt/bishop/home");
	umount("/mnt/bishop/boot/efi");
	umount("/mnt/bishop");
	_exit(1);
}

static int key(void)
{
	unsigned char b[8];
	struct pollfd p = { 0, POLLIN, 0 };
	ssize_t n;
	fflush(stdout);
	if ((n = read(0, b, 1)) <= 0) {
		eof = 1;
		return -1;
	}
	if (b[0] != 27)
		return b[0] == 127 ? 8 : b[0];
	if (poll(&p, 1, 60) <= 0 || read(0, b + 1, 1) != 1)
		return K_ESC;
	if (b[1] != '[' && b[1] != 'O')
		return K_ESC;
	if (read(0, b + 2, 1) != 1)
		return K_ESC;
	switch (b[2]) {
	case 'A': return K_UP;
	case 'B': return K_DOWN;
	case 'H': return K_HOME;
	case 'F': return K_END;
	}
	if (b[2] >= '1' && b[2] <= '6' && read(0, b + 3, 1) == 1 && b[3] == '~')
		return b[2] == '5' ? K_PGUP : b[2] == '6' ? K_PGDN : b[2] == '1' ? K_HOME : b[2] == '4' ? K_END : 0;
	return 0;
}

static void at(int r, int col)
{
	printf("\033[%d;%dH", r, col);
}

static void frame(const char *title, const char *help)
{
	printf("\033[0m\033[H\033[2J\033[1m  Bishop OS installer\033[0m  %s", title);
	at(rows, 3);
	printf("\033[2m%s\033[0m", help);
}

static void wait_key(const char *msg)
{
	at(rows - 2, 3);
	printf("\033[K%s", msg);
	key();
}

static void message(const char *title, const char *fmt, ...)
{
	char buf[2048], *line, *save;
	va_list ap;
	int r = 3;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	frame(title, "any key: back");
	for (line = strtok_r(buf, "\n", &save); line && r < rows - 2; line = strtok_r(NULL, "\n", &save)) {
		at(r++, 3);
		printf("%.*s", cols - 4, line);
	}
	key();
}

static int ask(const char *title, const char *question, char *buf, size_t size, int secret)
{
	char tmp[256], stars[61];
	size_t n;
	int k, row = 4, ok, w = cols - 8 > 60 ? 60 : cols - 8;
	snprintf(tmp, sizeof tmp, "%s", buf);
	n = strlen(tmp);
	memset(stars, '*', 60);
	stars[60] = 0;
	frame(title, "Enter: accept   Esc: cancel");
	for (const char *q = question; *q && row < rows - 4; row++) {
		size_t l = strcspn(q, "\n");
		at(row, 3);
		printf("%.*s", (int)(l < (size_t)cols - 4 ? l : (size_t)cols - 4), q);
		q += l + (q[l] == '\n');
	}
	row++;
	for (;;) {
		k = n < (size_t)w ? (int)n : w;
		at(row, 3);
		printf("\033[7m %-*.*s \033[0m", w, k, secret ? stars : tmp + n - k);
		k = key();
		if (k == '\r' || k == '\n' || k == K_ESC || k == 3 || k < 0) {
			if ((ok = k == '\r' || k == '\n'))
				snprintf(buf, size, "%s", tmp);
			memset(tmp, 0, sizeof tmp);
			return ok;
		}
		if (k == 8 && n)
			tmp[--n] = 0;
		else if (k == 21) {
			n = 0;
			tmp[0] = 0;
		} else if (k >= 32 && k < 256 && k != 127 && n + 1 < sizeof tmp && n + 1 < size) {
			tmp[n++] = k;
			tmp[n] = 0;
		}
	}
}

static int has(const char *hay, const char *needle)
{
	size_t i, j;
	for (i = 0; hay[i]; i++) {
		for (j = 0; needle[j] && hay[i + j] && (hay[i + j] | 32) == (needle[j] | 32); j++)
			;
		if (!needle[j])
			return 1;
	}
	return !*needle;
}

static int pick(const char *title, char **items, int n, int cur, int filter)
{
	static int shown[4096];
	char f[64] = "";
	int top = 0, m, i, k, h = rows - 6, sel;
	frame(title, filter ? "arrows: move   type: search   Enter: choose   Esc: back" : "arrows: move   Enter: choose   Esc: back");
	for (;;) {
		for (m = i = 0; i < n && m < 4096; i++)
			if (has(items[i], f))
				shown[m++] = i;
		for (sel = 0; sel < m && shown[sel] != cur; sel++)
			;
		if (sel == m)
			sel = 0;
		if (sel < top)
			top = sel;
		if (sel >= top + h)
			top = sel - h + 1;
		if (filter) {
			at(3, 3);
			printf("search: %s_\033[K", f);
		}
		for (i = top; i < top + h; i++) {
			at(5 + i - top, 3);
			if (i < m)
				printf("%s %.*s \033[0m", i == sel ? "\033[7m" : "", cols - 8, items[shown[i]]);
			printf("\033[K");
		}
		k = key();
		if (k == K_UP && sel > 0)
			cur = shown[sel - 1];
		else if (k == K_DOWN && sel + 1 < m)
			cur = shown[sel + 1];
		else if (k == K_PGUP && m)
			cur = shown[sel > h ? sel - h : 0];
		else if (k == K_PGDN && m)
			cur = shown[sel + h < m ? sel + h : m - 1];
		else if (k == K_HOME && m)
			cur = shown[0];
		else if (k == K_END && m)
			cur = shown[m - 1];
		else if ((k == '\r' || k == '\n') && m)
			return shown[sel];
		else if (k == K_ESC || k == 3 || k < 0)
			return -1;
		else if (filter && k == 8 && *f)
			f[strlen(f) - 1] = 0;
		else if (filter && k > 32 && k < 127 && strlen(f) + 1 < sizeof f) {
			f[strlen(f) + 1] = 0;
			f[strlen(f)] = k;
			top = 0;
		}
	}
}

static int yesno(const char *title, const char *question)
{
	char *items[] = { "No", "Yes" };
	char t[300];
	snprintf(t, sizeof t, "%s  -  %s", title, question);
	return pick(t, items, 2, 0, 0) == 1;
}

static int run(char *out, size_t size, char *const argv[])
{
	int p[2], st, lf;
	size_t n = 0;
	ssize_t r;
	pid_t pid;
	if (pipe(p) < 0)
		return -1;
	if ((pid = fork()) < 0)
		return -1;
	if (!pid) {
		lf = open(LOG, O_WRONLY | O_APPEND | O_CREAT, 0600);
		dup2(p[1], 1);
		if (lf >= 0)
			dup2(lf, 2);
		close(p[0]);
		close(p[1]);
		execvp(argv[0], argv);
		dprintf(2, "%s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(p[1]);
	while ((r = read(p[0], out ? out + n : (char[256]){ 0 }, out ? size - 1 - n : 256)) > 0)
		if (out)
			n += r;
	close(p[0]);
	if (out)
		out[n] = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static int sh(const char *cmd)
{
	char *argv[] = { "sh", "-c", (char *)cmd, NULL };
	return run(NULL, 0, argv);
}

static int interactive(char *const argv[])
{
	pid_t pid;
	int st;
	raw(0);
	if ((pid = fork()) == 0) {
		execvp(argv[0], argv);
		_exit(127);
	}
	while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	printf("\nPress Enter to go back to the installer.");
	fflush(stdout);
	for (int ch = 0; ch != '\n' && ch != EOF;)
		ch = getchar();
	raw(1);
	return pid > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static void nap(long ms)
{
	struct timespec t = { ms / 1000, ms % 1000 * 1000000 };
	nanosleep(&t, NULL);
}

static void slurp(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? 0 : read(fd, buf, size - 1);
	if (fd >= 0)
		close(fd);
	buf[n > 0 ? n : 0] = 0;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		buf[--n] = 0;
}

static int read_line(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	int ok = f && fgets(buf, size, f);
	if (f)
		fclose(f);
	if (!ok)
		return -1;
	buf[strcspn(buf, "\n")] = 0;
	return *buf ? 0 : -1;
}

static int put_file(const char *path, int mode, const char *fmt, ...)
{
	va_list ap;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode), ok;
	if (fd < 0)
		return -1;
	va_start(ap, fmt);
	ok = vdprintf(fd, fmt, ap) >= 0;
	va_end(ap);
	return close(fd) < 0 || !ok ? -1 : 0;
}

static long ram_mib(void)
{
	char buf[256], *p;
	slurp("/proc/meminfo", buf, sizeof buf);
	p = strstr(buf, "MemTotal:");
	return p ? strtol(p + 9, NULL, 10) / 1024 : 1024;
}

static void human(unsigned long long mib, char *out, size_t size)
{
	if (mib >= 1024 * 1024)
		snprintf(out, size, "%.1f TiB", mib / 1048576.0);
	else if (mib >= 1024)
		snprintf(out, size, "%.1f GiB", mib / 1024.0);
	else
		snprintf(out, size, "%llu MiB", mib);
}

static unsigned long long disk_mib(const char *dev)
{
	char path[128], buf[64];
	snprintf(path, sizeof path, "/sys/block/%s/size", dev + 5);
	slurp(path, buf, sizeof buf);
	return strtoull(buf, NULL, 10) / 2048;
}

static int belongs(const char *dev, const char *disk)
{
	char path[256];
	if (strncmp(dev, "/dev/", 5) || strncmp(disk, "/dev/", 5))
		return 0;
	if (!strcmp(dev, disk))
		return 1;
	snprintf(path, sizeof path, "/sys/block/%s/%s", disk + 5, dev + 5);
	return access(path, F_OK) == 0;
}

static const char *in_use(const char *disk)
{
	static char where[256];
	char line[512], *dev, *dir, *save;
	FILE *f = fopen("/proc/mounts", "r");
	*where = 0;
	while (f && !*where && fgets(line, sizeof line, f))
		if ((dev = strtok_r(line, " \t\n", &save)) && (dir = strtok_r(NULL, " \t\n", &save)) && belongs(dev, disk))
			snprintf(where, sizeof where, "%s", dir);
	if (f)
		fclose(f);
	f = fopen("/proc/swaps", "r");
	while (f && !*where && fgets(line, sizeof line, f))
		if ((dev = strtok_r(line, " \t\n", &save)) && belongs(dev, disk))
			snprintf(where, sizeof where, "swap");
	if (f)
		fclose(f);
	return *where ? where : NULL;
}

static int find_esp(const char *disk, char *out, size_t size)
{
	static const unsigned char esp[16] = { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
					       0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b };
	unsigned char h[512], e[128];
	unsigned long long lba;
	unsigned n, sz, i, ss = 512;
	int fd = open(disk, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ioctl(fd, 0x1268, &ss);
	if (pread(fd, h, sizeof h, ss) != (ssize_t)sizeof h || memcmp(h, "EFI PART", 8)) {
		close(fd);
		return 0;
	}
	memcpy(&lba, h + 72, 8);
	memcpy(&n, h + 80, 4);
	memcpy(&sz, h + 84, 4);
	for (i = 0; i < n && i < 256 && sz >= 128 && sz <= 4096; i++)
		if (pread(fd, e, 128, lba * ss + (unsigned long long)i * sz) == 128 && !memcmp(e, esp, 16)) {
			size_t l = strlen(disk);
			snprintf(out, size, "%s%s%u", disk, disk[l - 1] >= '0' && disk[l - 1] <= '9' ? "p" : "", i + 1);
			close(fd);
			return 1;
		}
	close(fd);
	return 0;
}

static int list_dir(const char *dir, const char *suffix, char **items, int max, int recurse, const char *prefix)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int n = 0;
	size_t sl = strlen(suffix);
	while (d && (e = readdir(d)) && n < max) {
		char path[512], name[256];
		struct stat st;
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		snprintf(name, sizeof name, "%s%s", prefix, e->d_name);
		if (stat(path, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (recurse) {
				char p2[256];
				snprintf(p2, sizeof p2, "%s/", name);
				n += list_dir(path, suffix, items + n, max - n, recurse - 1, p2);
			}
			continue;
		}
		if (l <= sl || strcmp(e->d_name + l - sl, suffix))
			continue;
		name[strlen(name) - sl] = 0;
		items[n++] = strdup(name);
	}
	if (d)
		closedir(d);
	return n;
}

static int cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void choose_from(const char *title, const char *dir, const char *suffix, int depth, char *val, size_t size)
{
	static char *items[4096];
	int n = list_dir(dir, suffix, items, 4096, depth, ""), i, cur = 0, r;
	qsort(items, n, sizeof *items, cmp);
	for (i = 0; i < n; i++)
		if (!strcmp(items[i], val))
			cur = i;
	if (!n)
		message(title, "Nothing found in %s.", dir);
	else if ((r = pick(title, items, n, cur, 1)) >= 0)
		snprintf(val, size, "%s", items[r]);
	for (i = 0; i < n; i++)
		free(items[i]);
}

static void choose_keymap(void)
{
	char *argv[] = { "keymap", c.keymap, NULL };
	choose_from("Keyboard layout", "/usr/share/keymaps", ".bmap", 0, c.keymap, sizeof c.keymap);
	run(NULL, 0, argv);
}

static void choose_tz(void)
{
	static char *items[1024];
	char *regions[64];
	int n = 0, i, r;
	DIR *d = opendir("/usr/share/zoneinfo");
	struct dirent *e;
	while (d && (e = readdir(d)) && n < 64) {
		char p[300];
		struct stat st;
		snprintf(p, sizeof p, "/usr/share/zoneinfo/%s", e->d_name);
		if (e->d_name[0] != '.' && e->d_name[0] >= 'A' && e->d_name[0] <= 'Z' && stat(p, &st) == 0 &&
		    (S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)))
			regions[n++] = strdup(e->d_name);
	}
	if (d)
		closedir(d);
	if (!n) {
		message("Time zone", "No time zones on this system: UTC is used.");
		snprintf(c.tz, sizeof c.tz, "UTC");
		return;
	}
	qsort(regions, n, sizeof *regions, cmp);
	r = pick("Time zone: region", regions, n, 0, 1);
	if (r >= 0) {
		char dir[300];
		struct stat st;
		snprintf(dir, sizeof dir, "/usr/share/zoneinfo/%s", regions[r]);
		if (stat(dir, &st) == 0 && S_ISREG(st.st_mode))
			snprintf(c.tz, sizeof c.tz, "%s", regions[r]);
		else {
			int m = list_dir(dir, "", items, 1024, 1, ""), k;
			qsort(items, m, sizeof *items, cmp);
			if (m && (k = pick("Time zone: city", items, m, 0, 1)) >= 0)
				snprintf(c.tz, sizeof c.tz, "%s/%s", regions[r], items[k]);
			for (k = 0; k < m; k++)
				free(items[k]);
		}
	}
	for (i = 0; i < n; i++)
		free(regions[i]);
}

static void choose_disk(void)
{
	static char lines[32][160], *items[32];
	char names[32][64], model[96], buf[64], size[32], path[160];
	DIR *d = opendir("/sys/block");
	struct dirent *e;
	int n = 0, r;
	while (d && (e = readdir(d)) && n < 32) {
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3) ||
		    !strncmp(e->d_name, "zram", 4) || !strncmp(e->d_name, "sr", 2))
			continue;
		snprintf(names[n], sizeof names[n], "/dev/%s", e->d_name);
		snprintf(path, sizeof path, "/sys/block/%s/device/model", e->d_name);
		slurp(path, model, sizeof model);
		snprintf(path, sizeof path, "/sys/block/%s/removable", e->d_name);
		slurp(path, buf, sizeof buf);
		human(disk_mib(names[n]), size, sizeof size);
		snprintf(lines[n], sizeof lines[n], "%-16s %10s  %s%s%s", names[n], size, model,
			 !strcmp(buf, "1") ? "  (removable)" : "", in_use(names[n]) ? "  (in use)" : "");
		items[n] = lines[n];
		n++;
	}
	if (d)
		closedir(d);
	if (!n) {
		message("Disk", "No disk found.");
		return;
	}
	if ((r = pick("Disk to install Bishop on", items, n, 0, 0)) < 0)
		return;
	if (in_use(names[r])) {
		message("Disk", "%s is in use (mounted on %s): choose another disk.", names[r], in_use(names[r]));
		return;
	}
	snprintf(c.disk, sizeof c.disk, "%s", names[r]);
	*c.esp = 0;
	if (c.layout == L_FREE)
		find_esp(c.disk, c.esp, sizeof c.esp);
}

static void choose_layout(void)
{
	char *items[] = { "Use the whole disk (everything on it is erased)",
			  "Use the whole disk, with /home on its own partition",
			  "Use the whole disk, partitions of my own",
			  "Use the free space only, keep the other systems" };
	char buf[32];
	int r = pick("Partitions", items, 4, c.layout, 0), i;
	if (r < 0)
		return;
	if (r == L_FREE) {
		char free_mb[32];
		char *argv[] = { "disk", "free", c.disk, NULL };
		if (!*c.disk) {
			message("Partitions", "Choose the disk first.");
			return;
		}
		if (!find_esp(c.disk, c.esp, sizeof c.esp)) {
			message("Partitions", "%s has no EFI system partition to share.\nUse the whole disk instead.", c.disk);
			return;
		}
		if (run(free_mb, sizeof free_mb, argv) || atol(free_mb) < 4096) {
			message("Partitions", "%s has %s MiB free in one piece: Bishop needs 4096 MiB or more.\n"
					      "Make room first (shrink another system from that system).", c.disk,
				*free_mb ? free_mb : "0");
			return;
		}
	}
	if (r == L_HOME) {
		snprintf(buf, sizeof buf, "%ld", c.rootgib ? c.rootgib : 40);
		if (!ask("Partitions", "Size of the system partition, in GiB (the rest goes to /home):", buf, sizeof buf, 0))
			return;
		if (atol(buf) < 4) {
			message("Partitions", "The system partition needs 4 GiB or more.");
			return;
		}
		c.rootgib = atol(buf);
	}
	if (r == L_CUSTOM) {
		char spec[256] = "", *tok, *save;
		for (i = 0; i < c.nparts; i++) {
			char one[32];
			if (c.parts[i].mib)
				snprintf(one, sizeof one, "%s%s:%ld", i ? " " : "", c.parts[i].role, c.parts[i].mib);
			else
				snprintf(one, sizeof one, "%s%s:rest", i ? " " : "", c.parts[i].role);
			strncat(spec, one, sizeof spec - strlen(spec) - 1);
		}
		if (!*spec)
			snprintf(spec, sizeof spec, "efi:512 swap:4096 root:40960 home:rest");
		if (!ask("Partitions", "Partitions in order, ROLE:MiB (efi, root, home, swap, data), the last one may be ROLE:rest:",
			 spec, sizeof spec, 0))
			return;
		c.nparts = 0;
		for (tok = strtok_r(spec, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
			char *colon = strchr(tok, ':'), *end;
			long mib = colon ? strtol(colon + 1, &end, 10) : 0;
			if (c.nparts == MAXP || !colon || colon - tok > 7 || colon == tok ||
			    (strcmp(colon + 1, "rest") && (*end || end == colon + 1 || mib < 1))) {
				message("Partitions", "%s: write ROLE:MiB, like root:40960, or ROLE:rest, %d at most.", tok, MAXP);
				c.nparts = 0;
				return;
			}
			snprintf(c.parts[c.nparts].role, sizeof c.parts[c.nparts].role, "%.*s", (int)(colon - tok), tok);
			c.parts[c.nparts].mib = strcmp(colon + 1, "rest") ? mib : 0;
			c.nparts++;
		}
	}
	c.layout = r;
}

static void choose_swap(void)
{
	char *items[] = { "No swap", "Swap file on the system partition", "Swap partition" };
	char buf[32];
	int r = pick("Swap", items, 3, c.swap, 0);
	if (r < 0)
		return;
	if (r != S_NONE) {
		snprintf(buf, sizeof buf, "%ld", c.swapmib);
		if (!ask("Swap", "Size of the swap, in MiB:", buf, sizeof buf, 0))
			return;
		if (atol(buf) < 64) {
			message("Swap", "The swap needs 64 MiB or more.");
			return;
		}
		c.swapmib = atol(buf);
	}
	c.swap = r;
}

static int set_password(const char *who, char *hash, size_t size)
{
	char a[256] = "", b[256] = "", q[128], *h;
	snprintf(q, sizeof q, "Password of %s:", who);
	if (!ask("Password", q, a, sizeof a, 1))
		return 0;
	snprintf(q, sizeof q, "Password of %s again:", who);
	if (!ask("Password", q, b, sizeof b, 1))
		return 0;
	if (strcmp(a, b) || !*a) {
		message("Password", strcmp(a, b) ? "The two passwords differ." : "An empty password is not allowed.");
		return 0;
	}
	h = account_hash(a);
	memset(a, 0, sizeof a);
	memset(b, 0, sizeof b);
	if (!h) {
		message("Password", "Cannot hash the password.");
		return 0;
	}
	snprintf(hash, size, "%s", h);
	return 1;
}

static void choose_root(void)
{
	char *items[] = { "Choose a password for root", "No root login (use an administrator account with doas)" };
	int r = pick("Root account", items, 2, !strcmp(c.roothash, "!"), 0);
	if (r == 0)
		set_password("root", c.roothash, sizeof c.roothash);
	else if (r == 1)
		snprintf(c.roothash, sizeof c.roothash, "!");
}

static void choose_users(void)
{
	char lines[MAXU + 1][96], *items[MAXU + 1];
	int i, r;
	for (;;) {
		for (i = 0; i < c.nusers; i++) {
			snprintf(lines[i], sizeof lines[i], "%-20s %s", c.users[i].name,
				 c.users[i].admin ? "administrator (doas)" : "user");
			items[i] = lines[i];
		}
		snprintf(lines[i], sizeof lines[i], "Add a user");
		items[i] = lines[i];
		if ((r = pick("Users  (Enter on a user: change or remove)", items, c.nusers + 1, c.nusers, 0)) < 0)
			return;
		if (r == c.nusers) {
			struct user u;
			memset(&u, 0, sizeof u);
			if (c.nusers == MAXU) {
				message("Users", "%d users at most here: add more after the install with useradd.", MAXU);
				continue;
			}
			if (!ask("Users", "Name of the user (lowercase letters, digits, - and _):", u.name, sizeof u.name, 0))
				continue;
			if (!account_name_ok(u.name) || !strcmp(u.name, "root")) {
				message("Users", "%s cannot be a user name.", u.name);
				continue;
			}
			for (i = 0; i < c.nusers && strcmp(c.users[i].name, u.name); i++)
				;
			if (i < c.nusers) {
				message("Users", "%s is already there.", u.name);
				continue;
			}
			if (!set_password(u.name, u.hash, sizeof u.hash))
				continue;
			u.admin = yesno("Users", "Administrator (can run commands as root with doas)?");
			c.users[c.nusers++] = u;
		} else {
			char *acts[] = { "Change the password", "Switch administrator / user", "Remove this user" };
			int a = pick(c.users[r].name, acts, 3, 0, 0);
			if (a == 0)
				set_password(c.users[r].name, c.users[r].hash, sizeof c.users[r].hash);
			else if (a == 1)
				c.users[r].admin = !c.users[r].admin;
			else if (a == 2) {
				if (!strcmp(c.autologin, c.users[r].name))
					*c.autologin = 0;
				memmove(c.users + r, c.users + r + 1, (c.nusers - r - 1) * sizeof *c.users);
				c.nusers--;
			}
		}
	}
}

static void choose_network(void)
{
	char *items[] = { "Automatic (DHCP)", "Fixed address", "Connect to a Wi-Fi network now" };
	char *ifs[16], names[16][32];
	int r = pick("Network", items, 3, c.net, 0), n = 0, k;
	DIR *d;
	struct dirent *e;
	if (r == 0)
		c.net = 0;
	if (r == 1) {
		d = opendir("/sys/class/net");
		while (d && (e = readdir(d)) && n < 16)
			if (e->d_name[0] != '.' && strcmp(e->d_name, "lo")) {
				snprintf(names[n], sizeof names[n], "%s", e->d_name);
				ifs[n] = names[n];
				n++;
			}
		if (d)
			closedir(d);
		if (!n) {
			message("Network", "No network card found.");
			return;
		}
		if ((k = pick("Network card", ifs, n, 0, 0)) < 0)
			return;
		snprintf(c.iface, sizeof c.iface, "%s", ifs[k]);
		if (!*c.addr)
			snprintf(c.addr, sizeof c.addr, "192.168.1.50/24");
		if (!ask("Network", "Address with its prefix length (like 192.168.1.50/24):", c.addr, sizeof c.addr, 0) ||
		    !strchr(c.addr, '/'))
			return;
		ask("Network", "Gateway (empty for none):", c.gw, sizeof c.gw, 0);
		if (!*c.dns)
			snprintf(c.dns, sizeof c.dns, "1.1.1.1");
		ask("Network", "DNS server:", c.dns, sizeof c.dns, 0);
		c.net = 1;
	}
	if (r == 2) {
		char name[128] = "";
		char *scan[] = { "wifi", NULL };
		if (interactive(scan))
			return;
		if (ask("Wi-Fi", "Name of the network to join:", name, sizeof name, 0) && *name) {
			char *conn[] = { "wifi", "connect", name, NULL };
			interactive(conn);
		}
	}
}

static void choose_packages(void)
{
	char lines[NEXTRA + 1][128], *items[NEXTRA + 1];
	int i, r = 0;
	for (;;) {
		for (i = 0; i < NEXTRA; i++) {
			snprintf(lines[i], sizeof lines[i], "[%c] %-12s %s", c.extra[i] ? 'x' : ' ', extras[i].name, extras[i].what);
			items[i] = lines[i];
		}
		snprintf(lines[i], sizeof lines[i], "More packages: %s", *c.more ? c.more : "(none)");
		items[i] = lines[i];
		if ((r = pick("Packages  (always installed: the base system)", items, NEXTRA + 1, r, 0)) < 0)
			return;
		if (r < NEXTRA)
			c.extra[r] = !c.extra[r];
		else
			ask("Packages", "More packages, separated by spaces (alpine/NAME, arch/NAME or debian/NAME need a network):",
			    c.more, sizeof c.more, 0);
	}
}

static int on_stick(int desk)
{
	const char *name = desks[desk].package;
	char *line = NULL;
	size_t cap = 0, len = strlen(name);
	int found = 0;
	FILE *f = fopen(DESKTOP "/INDEX", "r");
	if (!f)
		return 0;
	while (!found && getline(&line, &cap, f) > 0)
		found = !strncmp(line, name, len) && line[len] == '\t';
	free(line);
	fclose(f);
	return found;
}

static const char *desktop_names(void)
{
	static char names[160];
	int i;
	*names = 0;
	for (i = 1; i < NDESK; i++)
		if (c.desktops & 1 << i)
			snprintf(names + strlen(names), sizeof names - strlen(names), "%s%s", *names ? " + " : "", desks[i].name);
	return *names ? names : desks[D_NONE].name;
}

static void choose_desktops(void)
{
	static const int order[] = { D_NONE, D_KDE, D_GNOME, D_SWAY, D_SWAY_BISHOP, D_HYPRLAND, D_HYPRLAND_BISHOP };
	enum { COUNT = sizeof order / sizeof *order };
	char *items[COUNT], lines[COUNT][160];
	int i, r = 0;
	for (;;) {
		for (i = 0; i < COUNT; i++) {
			snprintf(lines[i], sizeof lines[i], "[%c] %s%s", (order[i] ? c.desktops & 1 << order[i] : !c.desktops) ? 'x' : ' ',
				 desks[order[i]].what, order[i] == D_NONE || on_stick(order[i]) ? "" : " (downloaded)");
			items[i] = lines[i];
		}
		if ((r = pick("Desktops  (Enter: add or remove, several can be chosen; Esc: done)", items, COUNT, r, 0)) < 0)
			return;
		c.desktops = order[r] ? c.desktops ^ 1 << order[r] : 0;
	}
}

static void choose_theme(void)
{
	char *items[] = { "Dark: Bishop's night wallpaper, with a dark bar, menus and terminal",
			  "Light: Bishop's day wallpaper, with a light bar, menus and terminal" };
	int r = pick("Theme  (of the login screen and of the desktops in Bishop's style)", items, 2, c.light, 0);
	if (r >= 0)
		c.light = r;
}

static void choose_boot(void)
{
	char *items[] = { "Add a Bishop entry to the boot menu of this computer", "Leave the boot menu alone",
			  "Extra kernel options" };
	int r = pick("Boot", items, 3, !c.entry, 0);
	if (r == 0 || r == 1)
		c.entry = r == 0;
	else if (r == 2)
		ask("Boot", "Extra kernel options (like nomodeset):", c.kopts, sizeof c.kopts, 0);
}

static void choose_comfort(void)
{
	char *items[MAXU + 1], *acts[] = { "Log in by itself at start", "Message shown after login" };
	int r = pick("Login", acts, 2, 0, 0), i;
	if (r == 0) {
		items[0] = "Nobody: always ask for the password";
		for (i = 0; i < c.nusers; i++)
			items[i + 1] = c.users[i].name;
		if ((r = pick("Log in by itself at start", items, c.nusers + 1, 0, 0)) >= 0)
			snprintf(c.autologin, sizeof c.autologin, "%s", r ? c.users[r - 1].name : "");
	} else if (r == 1)
		ask("Login", "Message shown after login (empty for none):", c.motd, sizeof c.motd, 0);
}

static int save(const char *path)
{
	FILE *f = fopen(path, "w");
	int i;
	if (!f)
		return -1;
	fchmod(fileno(f), 0600);
	fprintf(f, "keymap=%s\ndisk=%s\nlayout=%d\nrootgib=%ld\nswap=%d\nswapmib=%ld\nhost=%s\nroot=%s\ntz=%s\n", c.keymap,
		c.disk, c.layout, c.rootgib, c.swap, c.swapmib, c.host, c.roothash, c.tz);
	fprintf(f, "net=%d\niface=%s\naddr=%s\ngw=%s\ndns=%s\nmore=%s\nentry=%d\nkopts=%s\nautologin=%s\nmotd=%s\n", c.net,
		c.iface, c.addr, c.gw, c.dns, c.more, c.entry, c.kopts, c.autologin, c.motd);
	fprintf(f, "theme=%s\n", c.light ? "light" : "dark");
	for (i = 1; i < NDESK; i++)
		if (c.desktops & 1 << i)
			fprintf(f, "desktop=%d\n", i);
	for (i = 0; i < NEXTRA; i++)
		fprintf(f, "extra=%s:%d\n", extras[i].name, c.extra[i]);
	for (i = 0; i < c.nusers; i++)
		fprintf(f, "user=%s:%d:%s\n", c.users[i].name, c.users[i].admin, c.users[i].hash);
	for (i = 0; i < c.nparts; i++)
		fprintf(f, "part=%s:%ld\n", c.parts[i].role, c.parts[i].mib);
	return fclose(f);
}

#define STR(k, v) else if (!strcmp(line, k)) snprintf(v, sizeof v, "%s", val)
#define NUM(k, v) else if (!strcmp(line, k)) v = atol(val)

static int load(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512], *val;
	int i;
	if (!f)
		return -1;
	c.nusers = c.nparts = c.desktops = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		if (!(val = strchr(line, '=')))
			continue;
		*val++ = 0;
		if (0)
			;
		STR("keymap", c.keymap); STR("disk", c.disk); NUM("layout", c.layout); NUM("rootgib", c.rootgib);
		NUM("swap", c.swap); NUM("swapmib", c.swapmib); STR("host", c.host); STR("root", c.roothash);
		STR("tz", c.tz); NUM("net", c.net); STR("iface", c.iface); STR("addr", c.addr); STR("gw", c.gw);
		STR("dns", c.dns); STR("more", c.more); NUM("entry", c.entry); STR("kopts", c.kopts);
		STR("autologin", c.autologin); STR("motd", c.motd);
		else if (!strcmp(line, "desktop")) {
			if ((i = atoi(val)) < D_NONE || i >= NDESK) {
				fclose(f);
				return -1;
			}
			c.desktops |= i ? 1 << i : 0;
		} else if (!strcmp(line, "theme"))
			c.light = !strcmp(val, "light");
		else if (!strcmp(line, "extra")) {
			char *colon = strrchr(val, ':');
			for (i = 0; colon && i < NEXTRA; i++)
				if ((size_t)(colon - val) == strlen(extras[i].name) && !strncmp(val, extras[i].name, colon - val))
					c.extra[i] = atoi(colon + 1);
		} else if (!strcmp(line, "user") && c.nusers < MAXU) {
			char *a = strchr(val, ':'), *h = a ? strchr(a + 1, ':') : NULL;
			if (!h)
				continue;
			snprintf(c.users[c.nusers].name, sizeof c.users[c.nusers].name, "%.*s", (int)(a - val), val);
			c.users[c.nusers].admin = atoi(a + 1);
			snprintf(c.users[c.nusers].hash, sizeof c.users[c.nusers].hash, "%s", h + 1);
			if (account_name_ok(c.users[c.nusers].name))
				c.nusers++;
		} else if (!strcmp(line, "part") && c.nparts < MAXP) {
			char *colon = strchr(val, ':');
			if (!colon || colon - val > 7)
				continue;
			snprintf(c.parts[c.nparts].role, sizeof c.parts[c.nparts].role, "%.*s", (int)(colon - val), val);
			c.parts[c.nparts].mib = atol(colon + 1);
			c.nparts++;
		}
	}
	fclose(f);
	if (c.layout < L_WHOLE || c.layout > L_FREE || c.swap < S_NONE || c.swap > S_PART)
		return -1;
	if (*c.disk && c.layout == L_FREE)
		find_esp(c.disk, c.esp, sizeof c.esp);
	return 0;
}

static const char *problem(void)
{
	static char why[200];
	int i, admin = 0, rest = 0;
	long root_min = desks[D_NONE].mib;
	struct stat st;
	char path[128];
	for (i = 1; i < NDESK; i++)
		if (c.desktops & 1 << i && desks[i].mib > root_min)
			root_min = desks[i].mib;
	if (!*c.disk)
		return "choose the disk";
	if (stat(c.disk, &st) < 0 || !S_ISBLK(st.st_mode))
		return "the chosen disk is not there any more";
	if (in_use(c.disk))
		return "the chosen disk is in use: choose another one";
	if (!*c.roothash)
		return "choose the root password, or no root login";
	if (c.desktops && !c.nusers)
		return "a desktop needs a user: add one";
	for (i = 0; i < c.nusers; i++)
		admin |= c.users[i].admin;
	if (!strcmp(c.roothash, "!") && !admin)
		return "without root login, add an administrator user";
	if (!*c.host || strchr(c.host, '/') || strchr(c.host, ' '))
		return "give the computer a name without spaces";
	snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", c.tz);
	if (strstr(c.tz, "..") || stat(path, &st) < 0)
		return "choose the time zone";
	if (c.layout == L_CUSTOM) {
		int efi = 0, root = 0;
		for (i = 0; i < c.nparts; i++) {
			efi += !strcmp(c.parts[i].role, "efi");
			root += !strcmp(c.parts[i].role, "root");
			rest += !c.parts[i].mib;
			if (c.parts[i].mib < 0 || (c.parts[i].mib && c.parts[i].mib < (!strcmp(c.parts[i].role, "efi") ? 100 :
						    !strcmp(c.parts[i].role, "root") ? root_min : 16))) {
				snprintf(why, sizeof why, "a partition is too small: efi 100 MiB, root %ld MiB at least", root_min);
				return why;
			}
		}
		if (efi != 1 || root != 1)
			return "your partitions need exactly one efi and one root";
		if (c.swap == S_PART)
			return "with partitions of your own, put the swap partition in the list (swap:MiB)";
		if (rest > 1 || (rest && c.parts[c.nparts - 1].mib))
			return "only the last partition can take the rest";
	}
	if (c.layout == L_FREE && !*c.esp)
		return "the disk has no EFI system partition to share";
	{
		unsigned long long need = 0, have = disk_mib(c.disk);
		if (c.layout == L_CUSTOM)
			for (i = 0; i < c.nparts; i++)
				need += c.parts[i].mib ? c.parts[i].mib : strcmp(c.parts[i].role, "root") ? 64 : root_min;
		else
			need = (c.layout == L_FREE ? 0 : 512) + (c.swap == S_PART ? c.swapmib : 0) +
			       (c.layout == L_HOME ? c.rootgib * 1024 + 1024 : root_min) + (c.swap == S_FILE ? c.swapmib : 0) + 8;
		if (c.layout == L_HOME && c.rootgib * 1024 < root_min) {
			snprintf(why, sizeof why, "a desktop needs a system partition of %ld GiB at least", root_min / 1024);
			return why;
		}
		if (c.layout == L_FREE) {
			char free_mb[32];
			char *argv[] = { "disk", "free", c.disk, NULL };
			have = run(free_mb, sizeof free_mb, argv) ? 0 : strtoull(free_mb, NULL, 10);
		}
		if (need > have) {
			char a[32], b[32];
			human(need, a, sizeof a);
			human(have, b, sizeof b);
			snprintf(why, sizeof why, "the partitions need %s, there is %s", a, b);
			return why;
		}
	}
	return NULL;
}

static void summary(char *buf, size_t size)
{
	char extra[256] = "", users[400] = "", dsize[32];
	int i;
	human(disk_mib(c.disk), dsize, sizeof dsize);
	for (i = 0; i < NEXTRA; i++)
		if (c.extra[i]) {
			strncat(extra, " ", sizeof extra - strlen(extra) - 1);
			strncat(extra, extras[i].name, sizeof extra - strlen(extra) - 1);
		}
	for (i = 0; i < c.nusers; i++) {
		char one[64];
		snprintf(one, sizeof one, "%s%s%s", i ? ", " : "", c.users[i].name, c.users[i].admin ? " (admin)" : "");
		strncat(users, one, sizeof users - strlen(users) - 1);
	}
	snprintf(buf, size,
		 "Disk:        %s (%s)\n%s\n"
		 "Swap:        %s %ld MiB\n"
		 "Computer:    %s, keyboard %s, time zone %s\n"
		 "Root:        %s\nUsers:       %s\n"
		 "Network:     %s %s %s\n"
		 "Packages:    base%s %s\n"
		 "Desktops:    %s, %s theme\n"
		 "Boot entry:  %s %s\nAuto login:  %s\n",
		 c.disk, dsize,
		 c.layout == L_FREE ? "             ONLY THE FREE SPACE IS USED, the other systems stay"
				    : "             EVERYTHING ON THIS DISK WILL BE ERASED",
		 c.swap == S_NONE ? "none" : c.swap == S_FILE ? "file" : "partition", c.swap ? c.swapmib : 0, c.host, c.keymap,
		 c.tz, !strcmp(c.roothash, "!") ? "no login" : "password set", *users ? users : "none",
		 c.net == 1 ? "fixed" : "DHCP", c.net == 1 ? c.iface : "", c.net == 1 ? c.addr : "", extra, c.more,
		 desktop_names(), c.light ? "light" : "dark", c.entry ? "yes" : "no", c.kopts, *c.autologin ? c.autologin : "nobody");
}

static int step_row = 3;

static void step(const char *what)
{
	at(step_row++, 3);
	printf("%s", what);
	fflush(stdout);
}

static void add_desktops(int here)
{
	char cmd[400], names[200] = "";
	int i, bad;
	for (i = 1; i < NDESK; i++)
		if (c.desktops & 1 << i && on_stick(i) == here)
			snprintf(names + strlen(names), sizeof names - strlen(names), "%s ", desks[i].package);
	if (!*names)
		return;
	step(here ? "Installing the desktops (a few minutes)" : "Downloading and installing the desktops (several minutes)");
	bad = here && (mkdir(T "/run/desktop", 0755) < 0 || mount(DESKTOP, T "/run/desktop", NULL, MS_BIND, NULL) < 0);
	snprintf(cmd, sizeof cmd, "chroot " T " bpk %s -y install %sfirefox", here ? "-R /run/desktop" : "", names);
	bad = bad || sh(cmd);
	if (here)
		umount2(T "/run/desktop", MNT_DETACH);
	if (bad) {
		snprintf(cmd, sizeof cmd, "Not installed. After the restart, run: bpk -y install %sfirefox", names);
		step(cmd);
	}
}

static int failed(const char *what)
{
	char tail[1500] = "";
	int fd = open(LOG, O_RDONLY), n;
	off_t end = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
	if (fd >= 0) {
		lseek(fd, end > 1400 ? end - 1400 : 0, SEEK_SET);
		n = read(fd, tail, sizeof tail - 1);
		tail[n > 0 ? n : 0] = 0;
		close(fd);
	}
	umount(T "/dev");
	umount(T "/home");
	umount(T "/boot/efi");
	umount(T);
	message("The install stopped", "%s.\n\nEnd of %s:\n%s", what, LOG, tail);
	return 0;
}

static int part_number(const char *dev)
{
	size_t l = strlen(dev);
	while (l && dev[l - 1] >= '0' && dev[l - 1] <= '9')
		l--;
	return atoi(dev + l);
}

static int fat_id(const char *dev, char *out, size_t size)
{
	unsigned char b[512];
	int fd = open(dev, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : pread(fd, b, sizeof b, 0);
	int k;
	if (fd >= 0)
		close(fd);
	if (n != (ssize_t)sizeof b || b[510] != 0x55 || b[511] != 0xaa)
		return -1;
	k = memcmp(b + 82, "FAT32", 5) ? 39 : 67;
	snprintf(out, size, "%02X%02X-%02X%02X", b[k + 3], b[k + 2], b[k + 1], b[k]);
	return 0;
}

static struct target {
	char esp[64], root[64], home[64], swap[64], espid[64], rootid[64], homeid[64], swapid[64];
} new;

static int missing(const char *dev)
{
	return !*dev || access(dev, F_OK);
}

static int parts_missing(void)
{
	return missing(new.root) || missing(new.esp) || (*new.home && missing(new.home)) || (*new.swap && missing(new.swap));
}

static int plan_parts(char spec[][32])
{
	int i, k = 0;
	if (c.layout == L_CUSTOM) {
		for (i = 0; i < c.nparts; i++)
			if (c.parts[i].mib)
				snprintf(spec[k++], 32, "%s:%ld", c.parts[i].role, c.parts[i].mib);
			else
				snprintf(spec[k++], 32, "%s:rest", c.parts[i].role);
		return k;
	}
	if (c.layout != L_FREE)
		snprintf(spec[k++], 32, "efi:512");
	if (c.swap == S_PART)
		snprintf(spec[k++], 32, "swap:%ld", c.swapmib);
	if (c.layout == L_HOME) {
		snprintf(spec[k++], 32, "root:%ld", c.rootgib * 1024);
		snprintf(spec[k++], 32, "home:rest");
	} else {
		snprintf(spec[k++], 32, "root:rest");
	}
	return k;
}

static int make_parts(void)
{
	char out[2048], spec[MAXP + 2][32], *argv[MAXP + 8], *line, *save;
	int n = 0, i, k = plan_parts(spec);
	argv[n++] = "disk";
	argv[n++] = c.layout == L_FREE ? "add" : "gpt";
	argv[n++] = c.disk;
	for (i = 0; i < k; i++)
		argv[n++] = spec[i];
	argv[n] = NULL;
	if (run(out, sizeof out, argv))
		return failed("Making the partitions failed");
	memset(&new, 0, sizeof new);
	for (line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *role = strchr(line, ' ');
		if (!role)
			continue;
		*role++ = 0;
		if (!strcmp(role, "efi"))
			snprintf(new.esp, sizeof new.esp, "%s", line);
		else if (!strcmp(role, "root"))
			snprintf(new.root, sizeof new.root, "%s", line);
		else if (!strcmp(role, "home") && !*new.home)
			snprintf(new.home, sizeof new.home, "%s", line);
		else if (!strcmp(role, "swap") && !*new.swap)
			snprintf(new.swap, sizeof new.swap, "%s", line);
	}
	if (c.layout == L_FREE)
		snprintf(new.esp, sizeof new.esp, "%s", c.esp);
	for (i = 0; i < 50 && parts_missing(); i++)
		nap(200);
	return parts_missing() ? failed("The new partitions did not show up") : 1;
}

static int format(const char *dev, const char *type, const char *label, char *id, size_t size)
{
	char *fs[] = { "mkfs", "-t", (char *)type, "-L", (char *)label, (char *)dev, NULL };
	char *swap[] = { "mkswap", "-L", (char *)label, (char *)dev, NULL };
	if (run(id, size, strcmp(type, "swap") ? fs : swap))
		return 0;
	id[strcspn(id, "\n")] = 0;
	return 1;
}

static int format_parts(void)
{
	if (c.layout == L_FREE) {
		if (fat_id(new.esp, new.espid, sizeof new.espid) < 0)
			return failed("The EFI partition cannot be read");
	} else if (!format(new.esp, "vfat", "EFI", new.espid, sizeof new.espid)) {
		return failed("Formatting the EFI partition failed");
	}
	if (!format(new.root, "ext4", "bishop", new.rootid, sizeof new.rootid))
		return failed("Formatting the system partition failed");
	if (*new.home && !format(new.home, "ext4", "home", new.homeid, sizeof new.homeid))
		return failed("Formatting the home partition failed");
	if (*new.swap && !format(new.swap, "swap", "swap", new.swapid, sizeof new.swapid))
		return failed("Making the swap partition failed");
	if (!*new.espid || !*new.rootid || (*new.home && !*new.homeid) || (*new.swap && !*new.swapid))
		return failed("A partition got no UUID");
	return 1;
}

static int mount_parts(void)
{
	mkdir("/mnt", 0755);
	mkdir(T, 0755);
	if (mount(new.root, T, "ext4", 0, NULL) < 0)
		return failed("The system partition cannot be mounted");
	mkdir(T "/boot", 0755);
	mkdir(T "/boot/efi", 0755);
	if (mount(new.esp, T "/boot/efi", "vfat", 0, NULL) < 0)
		return failed("The EFI partition cannot be mounted");
	mkdir(T "/home", 0755);
	if (*new.home && mount(new.home, T "/home", "ext4", 0, NULL) < 0)
		return failed("The home partition cannot be mounted");
	return 1;
}

static int add_base(void)
{
	char cmd[1024];
	int i;
	snprintf(cmd, sizeof cmd, "bpk -r " T " -R " REPO " -y install %s", base_pkgs);
	for (i = 0; i < NEXTRA; i++)
		if (c.extra[i])
			snprintf(cmd + strlen(cmd), sizeof cmd - strlen(cmd), " %s", extras[i].name);
	if (sh(cmd))
		return failed("Installing the packages failed");
	if (sh("mkdir -p " T "/var/cache/bpk && cp " REPO "/*.bpk " REPO "/INDEX " T "/var/cache/bpk/"))
		return failed("Copying the packages failed");
	return 1;
}

static int add_more(void)
{
	char cmd[1024], more[256], *name, *save;
	snprintf(more, sizeof more, "%s", c.more);
	for (name = strtok_r(more, " ", &save); name; name = strtok_r(NULL, " ", &save)) {
		char *slash = strchr(name, '/');
		if (*name == '-' || name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789+-._/")])
			return failed("A package name has odd characters");
		if (slash) {
			snprintf(cmd, sizeof cmd, "bpk -r " T " update %.*s", (int)(slash - name), name);
			if (sh(cmd))
				return failed("The package list could not be downloaded (is the network up?)");
		}
		snprintf(cmd, sizeof cmd, "bpk -r " T " -y install %s", name);
		if (sh(cmd))
			return failed("Installing one of the more packages failed");
	}
	return 1;
}

static int write_fstab(void)
{
	char text[1024];
	size_t n;
	snprintf(text, sizeof text, "UUID=%s / ext4 defaults 0 1\nUUID=%s /boot/efi vfat umask=0077 0 2\n", new.rootid, new.espid);
	n = strlen(text);
	if (*new.home)
		n += snprintf(text + n, sizeof text - n, "UUID=%s /home ext4 defaults 0 2\n", new.homeid);
	if (*new.swap)
		n += snprintf(text + n, sizeof text - n, "UUID=%s none swap defaults 0 0\n", new.swapid);
	if (c.swap == S_FILE)
		snprintf(text + n, sizeof text - n, "/swapfile none swap defaults 0 0\n");
	return put_file(T "/etc/fstab", 0644, "%s", text);
}

static int write_settings(void)
{
	char path[256], mib[32];
	char *swapfile[] = { "mkswap", T "/swapfile", mib, NULL };
	snprintf(mib, sizeof mib, "%ld", c.swapmib);
	if (c.swap == S_FILE && run(NULL, 0, swapfile))
		return failed("Making the swap file failed");
	if (write_fstab() || put_file(T "/etc/hostname", 0644, "%s\n", c.host) ||
	    put_file(T "/etc/keymap", 0644, "%s\n", c.keymap) ||
	    put_file(T "/etc/theme", 0644, "%s\n", c.light ? "light" : "dark"))
		return failed("Writing the settings failed");
	unlink(T "/etc/localtime");
	snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", c.tz);
	if (symlink(path, T "/etc/localtime") < 0)
		return failed("Setting the time zone failed");
	if (c.net == 1 && (put_file(T "/etc/network.conf", 0644, "static %s %s %s\n", c.iface, c.addr, c.gw) ||
			   (*c.dns && put_file(T "/etc/resolv.conf", 0644, "nameserver %s\n", c.dns))))
		return failed("Writing the network settings failed");
	if (access("/etc/wifi.conf", F_OK) == 0 && sh("cp -p /etc/wifi.conf " T "/etc/wifi.conf"))
		return failed("Copying the Wi-Fi networks failed");
	if (*c.autologin && put_file(T "/etc/autologin", 0644, "%s\n", c.autologin))
		return failed("Writing the automatic login failed");
	if (*c.motd && put_file(T "/etc/motd", 0644, "%s\n", c.motd))
		return failed("Writing the message failed");
	return 1;
}

static int write_password(const char *user, const char *hash)
{
	char line[300];
	snprintf(line, sizeof line, "%s:%s:%ld:0:99999:7:::", user, hash, (long)(time(NULL) / 86400));
	return account_put(T "/etc/shadow", user, line) >= 0;
}

static int add_accounts(void)
{
	int i;
	if (!write_password("root", c.roothash))
		return failed("Setting the root password failed");
	for (i = 0; i < c.nusers; i++) {
		struct user *u = &c.users[i];
		char *argv[] = { "chroot", T, "useradd", "-m", "-G", u->admin ? "wheel,audio,video" : "audio,video", u->name, NULL };
		if (run(NULL, 0, argv))
			return failed("Creating a user failed");
		if (!write_password(u->name, u->hash))
			return failed("Setting a password failed");
	}
	return 1;
}

static void install_desktops(void)
{
	mkdir(T "/proc", 0755);
	mkdir(T "/sys", 0755);
	mkdir(T "/run", 0755);
	if (mount("proc", T "/proc", "proc", 0, NULL) < 0 || mount("sysfs", T "/sys", "sysfs", 0, NULL) < 0 ||
	    mount("tmpfs", T "/run", "tmpfs", 0, "mode=755") < 0 ||
	    (c.net != 1 && access("/etc/resolv.conf", F_OK) == 0 && sh("cp /etc/resolv.conf " T "/etc/resolv.conf"))) {
		step("The desktops were not installed: add them with bpk after the restart");
	} else {
		add_desktops(1);
		add_desktops(0);
	}
	umount2(T "/run", MNT_DETACH);
	umount2(T "/sys", MNT_DETACH);
	umount2(T "/proc", MNT_DETACH);
}

static int make_bootable(void)
{
	static const char loader[] = "/EFI/bishop/bishop-boot.efi";
	int uefi = access("/sys/firmware/efi", F_OK) == 0, fallback;
	const char *space = *c.kopts ? " " : "";
	char num[16];
	char *entry[] = { "efiboot", "add", c.disk, num, (char *)loader, "Bishop", NULL };
	char *bios[] = { "bishop-boot", "bios", c.disk, T "/usr/lib/bishop-boot", NULL };
	mkdir(T "/boot/efi/EFI/BOOT", 0755);
	if (put_file(T "/boot/efi/EFI/bishop/boot.cfg", 0644,
		     "timeout 3\ntitle Bishop OS\noptions root=UUID=%s%s%s\n"
		     "title Bishop OS (safe mode)\noptions root=UUID=%s loglevel=7 nomodeset%s%s\n",
		     new.rootid, space, c.kopts, new.rootid, space, c.kopts))
		return failed("Writing the boot menu failed");
	fallback = c.layout != L_FREE || access(T "/boot/efi/EFI/BOOT/BOOTX64.EFI", F_OK);
	if (fallback && sh("cp " T "/boot/efi/EFI/bishop/bishop-boot.efi " T "/boot/efi/EFI/BOOT/BOOTX64.EFI"))
		return failed("Copying the boot loader failed");
	snprintf(num, sizeof num, "%d", part_number(new.esp));
	if (c.entry && uefi && run(NULL, 0, entry))
		step(fallback ? "No boot entry was written: the computer will start Bishop from EFI/BOOT/BOOTX64.EFI"
			      : "No boot entry was written: add one later with efiboot, or choose EFI/bishop/bishop-boot.efi in the firmware menu");
	if ((!uefi || c.layout == L_WHOLE || c.layout == L_HOME) && run(NULL, 0, bios) && !uefi)
		return failed("This computer starts with a BIOS, and the BIOS boot code could not be written");
	return 1;
}

static int install(void)
{
	unlink(LOG);
	frame("Installing", "please wait");
	step_row = 3;
	step("Making the partitions");
	if (!make_parts())
		return 0;
	step("Formatting");
	if (!format_parts() || !mount_parts())
		return 0;
	step("Installing the packages");
	if (!add_base())
		return 0;
	if (*c.more) {
		step("Installing more packages");
		if (!add_more())
			return 0;
	}
	step("Writing the settings");
	if (!write_settings())
		return 0;
	step("Creating the accounts");
	mkdir(T "/dev", 0755);
	if (mount("devtmpfs", T "/dev", "devtmpfs", 0, NULL) < 0)
		return failed("Cannot prepare the new system");
	if (!add_accounts())
		return 0;
	if (c.desktops)
		install_desktops();
	umount(T "/dev");
	step("Making the computer start Bishop");
	if (!make_bootable())
		return 0;
	sync();
	umount(T "/home");
	umount(T "/boot/efi");
	if (umount(T) < 0)
		return failed("The new system cannot be unmounted");
	step("");
	step("Bishop is installed. Remove the USB stick and restart (reboot).");
	wait_key("Press a key.");
	return 1;
}

static void menu(void)
{
	char lines[20][200], *items[20], sum[2048], ram[32], val[160];
	int cur = 0, r, i;
	for (;;) {
		const char *why = problem();
		human(ram_mib(), ram, sizeof ram);
		i = 0;
#define ITEM(...) snprintf(lines[i], sizeof lines[i], __VA_ARGS__), items[i] = lines[i], i++
		ITEM("%-22s %s", "Keyboard layout", c.keymap);
		if (*c.disk) {
			char s[32];
			human(disk_mib(c.disk), s, sizeof s);
			snprintf(val, sizeof val, "%s (%s)", c.disk, s);
		}
		ITEM("%-22s %s", "Disk", *c.disk ? val : "(choose)");
		ITEM("%-22s %s", "Partitions",
		     c.layout == L_WHOLE ? "whole disk" : c.layout == L_HOME ? "whole disk, separate /home" :
		     c.layout == L_CUSTOM ? "my own partitions" : "free space only");
		if (c.swap == S_NONE)
			ITEM("%-22s %s", "Swap", "none");
		else
			ITEM("%-22s %s, %ld MiB (memory: %s)", "Swap", c.swap == S_FILE ? "file" : "partition", c.swapmib, ram);
		ITEM("%-22s %s", "Computer name", c.host);
		ITEM("%-22s %s", "Root account", !*c.roothash ? "(choose)" : !strcmp(c.roothash, "!") ? "no login" : "password set");
		ITEM("%-22s %d", "Users", c.nusers);
		ITEM("%-22s %s", "Time zone", c.tz);
		ITEM("%-22s %s%s", "Network", c.net == 1 ? "fixed address on " : "automatic (DHCP)", c.net == 1 ? c.iface : "");
		ITEM("%-22s base + %d %s", "Packages", c.extra[0] + c.extra[1] + c.extra[2] + c.extra[3] + c.extra[4],
		     *c.more ? "+ more" : "");
		ITEM("%-22s %s", "Desktops", desktop_names());
		ITEM("%-22s %s", "Theme", c.light ? "light" : "dark");
		ITEM("%-22s %s%s%s", "Boot", c.entry ? "boot menu entry" : "no boot menu entry", *c.kopts ? ", options: " : "", c.kopts);
		ITEM("%-22s %s", "Login", *c.autologin ? c.autologin : "ask for the password");
		ITEM("%s", "Save these choices to a file");
		ITEM("%s", why ? "Install (not ready yet)" : "\033[1mInstall\033[0m");
		ITEM("%s", "Quit without installing");
		if ((r = pick(why ? why : "ready to install", items, i, cur, 0)) < 0 && eof)
			return;
		if (r < 0)
			r = i - 1;
		cur = r;
		switch (r) {
		case 0: choose_keymap(); break;
		case 1: choose_disk(); break;
		case 2: choose_layout(); break;
		case 3: choose_swap(); break;
		case 4: ask("Computer name", "Name of this computer:", c.host, sizeof c.host, 0); break;
		case 5: choose_root(); break;
		case 6: choose_users(); break;
		case 7: choose_tz(); break;
		case 8: choose_network(); break;
		case 9: choose_packages(); break;
		case 10: choose_desktops(); break;
		case 11: choose_theme(); break;
		case 12: choose_boot(); break;
		case 13: choose_comfort(); break;
		case 14: {
			char p[200] = "/root/bishop-install.conf";
			if (ask("Save", "File to save the choices to (passwords are kept as hashes):", p, sizeof p, 0))
				message("Save", save(p) == 0 ? "Saved to %s.\nInstall the same way later with: bishop-install -c %s"
							      : "Cannot write %s.", p, p);
			break;
		}
		case 15:
			if (why) {
				message("Install", "Not ready yet: %s.", why);
				break;
			}
			summary(sum, sizeof sum);
			{
				char yes[8] = "";
				char text[2400];
				snprintf(text, sizeof text, "%s\nType yes to install:", sum);
				if (ask("Last check", text, yes, sizeof yes, 0) && !strcmp(yes, "yes") && install())
					return;
			}
			break;
		default:
			if (yesno("Quit", "Leave without installing?"))
				return;
		}
	}
}

int main(int argc, char **argv)
{
	if (getuid()) {
		fprintf(stderr, "bishop-install: run it as root\n");
		return 1;
	}
	if (access(REPO "/INDEX", F_OK)) {
		fprintf(stderr, "bishop-install: no packages in " REPO "\n");
		return 1;
	}
	if (!isatty(0) || !isatty(1)) {
		fprintf(stderr, "bishop-install: run it on a terminal\n");
		return 1;
	}
	if (read_line("/etc/keymap", c.keymap, sizeof c.keymap) < 0 &&
	    (sh("keymap guess > /tmp/.bishop-keymap 2> /dev/null") || read_line("/tmp/.bishop-keymap", c.keymap, sizeof c.keymap) < 0))
		snprintf(c.keymap, sizeof c.keymap, "us");
	snprintf(c.host, sizeof c.host, "bishop");
	snprintf(c.tz, sizeof c.tz, "Europe/Paris");
	c.swap = S_FILE;
	c.swapmib = ram_mib() > 8192 ? 8192 : ram_mib();
	c.entry = 1;
	c.rootgib = 40;
	for (int i = 0; i < NEXTRA; i++)
		c.extra[i] = 1;
	if (argc == 3 && !strcmp(argv[1], "-c")) {
		if (load(argv[2]) < 0) {
			fprintf(stderr, "bishop-install: %s: not a saved configuration\n", argv[2]);
			return 1;
		}
	} else if (argc != 1) {
		fprintf(stderr, "usage: bishop-install [-c saved-choices]\n");
		return 2;
	}
	signal(SIGTERM, on_signal);
	signal(SIGHUP, on_signal);
	signal(SIGINT, on_signal);
	raw(1);
	menu();
	raw(0);
	return 0;
}
