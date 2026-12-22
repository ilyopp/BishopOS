#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROOT "/var/lib/bpk/roots/alpine"

static const char *const common[] = { "alpine/elogind", "alpine/polkit-elogind", "alpine/sddm", "alpine/mesa-dri-gallium",
	"alpine/mesa-vulkan-swrast", "alpine/pipewire", "alpine/pipewire-pulse", "alpine/pipewire-alsa", "alpine/wireplumber",
	"alpine/xkeyboard-config", "alpine/font-noto", "alpine/font-awesome-free", "alpine/qt6-qtwayland",
	"alpine/bluez", "alpine/pipewire-spa-bluez", "alpine/upower", "alpine/udisks2", "alpine/xdg-utils", NULL };
static const char *const kde[] = { "alpine/plasma-desktop-meta", "alpine/konsole", "alpine/dolphin", "alpine/kate", "alpine/ark",
	"alpine/bluedevil", "alpine/powerdevil", NULL };
static const char *const hypr[] = { "alpine/hyprland", "alpine/hyprpolkitagent", "alpine/hyprland-wallpapers",
	"alpine/xdg-desktop-portal-wlr", "alpine/xdg-desktop-portal-gtk", "alpine/xwayland", "alpine/kitty", "alpine/waybar",
	"alpine/wofi", "alpine/swaybg", "alpine/adwaita-icon-theme", "alpine/pavucontrol", "alpine/blueman",
	"alpine/brightnessctl", "alpine/thunar", "alpine/gvfs", NULL };

static const char *const keymaps[][3] = { { "be-latin1", "be", "" }, { "colemak", "us", "colemak" }, { "de_CH-latin1", "ch", "" },
	{ "de-latin1", "de", "" }, { "dvorak", "us", "dvorak" }, { "es", "es", "" }, { "fr", "fr", "" },
	{ "fr_CH-latin1", "ch", "fr" }, { "it", "it", "" }, { "uk", "gb", "" }, { "us", "us", "" } };

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "bishop-desktop: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static int run(char *const argv[])
{
	pid_t pid = fork();
	int st;
	if (pid == 0) {
		execvp(argv[0], argv);
		fprintf(stderr, "bishop-desktop: %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &st, 0) < 0)
		return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void put(const char *path, const char *text)
{
	char tmp[512];
	FILE *f;
	snprintf(tmp, sizeof tmp, "%s.new", path);
	if (!(f = fopen(tmp, "w")) || fputs(text, f) < 0 || fclose(f) || rename(tmp, path) < 0)
		die("%s: %s", path, strerror(errno));
}

static void mkdirs(const char *path)
{
	char p[512], *s;
	snprintf(p, sizeof p, "%s", path);
	for (s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
}

static void keyboard(void)
{
	char map[64] = "us", env[4096] = "", line[512], text[1024];
	const char *layout = "us", *variant = "";
	FILE *f;
	size_t i;
	if ((f = fopen("/etc/keymap", "r"))) {
		if (fgets(map, sizeof map, f))
			map[strcspn(map, " \t\n")] = 0;
		fclose(f);
	}
	for (i = 0; i < sizeof keymaps / sizeof *keymaps; i++)
		if (!strcmp(map, keymaps[i][0])) {
			layout = keymaps[i][1];
			variant = keymaps[i][2];
		}
	if ((f = fopen(ROOT "/etc/environment", "r"))) {
		while (fgets(line, sizeof line, f))
			if (strncmp(line, "XKB_DEFAULT_", 12) && strlen(env) + strlen(line) < sizeof env)
				strcat(env, line);
		fclose(f);
	}
	snprintf(text, sizeof text, "%sXKB_DEFAULT_LAYOUT=%s\n%s%s%s", env, layout, *variant ? "XKB_DEFAULT_VARIANT=" : "", variant,
		 *variant ? "\n" : "");
	put(ROOT "/etc/environment", text);
	mkdirs(ROOT "/etc/X11/xorg.conf.d");
	snprintf(text, sizeof text,
		 "Section \"InputClass\"\n\tIdentifier \"keyboard\"\n\tMatchIsKeyboard \"on\"\n\tOption \"XkbLayout\" \"%s\"\n%s%s%s"
		 "EndSection\n",
		 layout, *variant ? "\tOption \"XkbVariant\" \"" : "", variant, *variant ? "\"\n" : "");
	put(ROOT "/etc/X11/xorg.conf.d/00-keyboard.conf", text);
	mkdirs(ROOT "/etc/sddm.conf.d");
	snprintf(text, sizeof text,
		 "[General]\nGreeterEnvironment=QT_WAYLAND_SHELL_INTEGRATION=layer-shell,XKB_DEFAULT_LAYOUT=%s%s%s\n", layout,
		 *variant ? ",XKB_DEFAULT_VARIANT=" : "", variant);
	put(ROOT "/etc/sddm.conf.d/10-bishop-keyboard.conf", text);
	printf("Keyboard for the desktop: %s%s%s\n", layout, *variant ? " " : "", variant);
}

static const char hyprland_start[] =
	"#!/bin/sh\n"
	"conf=${XDG_CONFIG_HOME:-$HOME/.config}/hypr\n"
	"if [ ! -e \"$conf/hyprland.conf\" ] && [ ! -e \"$conf/hyprland.lua\" ] && [ -r /usr/share/hypr/hyprland.conf ]; then\n"
	"\tmkdir -p \"$conf\"\n"
	"\tset -- -e 's/^$menu = .*/$menu = wofi --show drun/' -e 's/^$fileManager = .*/$fileManager = thunar/'\n"
	"\tset -- \"$@\" -e \"s/^\\( *kb_layout =\\).*/\\1 ${XKB_DEFAULT_LAYOUT:-us}/\"\n"
	"\tset -- \"$@\" -e \"s/^\\( *kb_variant =\\).*/\\1 $XKB_DEFAULT_VARIANT/\"\n"
	"\tfor key in 1 2 3 4 5 6 7 8 9 10; do\n"
	"\t\tset -- \"$@\" -e \"s/, $((key % 10)), \\([a-z]*workspace\\), $key\\$/, code:$((key + 9)), \\1, $key/\"\n"
	"\tdone\n"
	"\t{\n"
	"\t\tsed \"$@\" /usr/share/hypr/hyprland.conf\n"
	"\t\techo 'exec-once = waybar'\n"
	"\t\techo 'exec-once = /usr/libexec/hyprpolkitagent'\n"
	"\t} > \"$conf/hyprland.conf.new\" && mv \"$conf/hyprland.conf.new\" \"$conf/hyprland.conf\"\n"
	"fi\n"
	"/usr/local/bin/bishop-sound &\n"
	"exec start-hyprland\n";

static void program(const char *path, const char *text)
{
	put(path, text);
	if (chmod(path, 0755) < 0)
		die("%s: %s", path, strerror(errno));
}

static void sessions(int hyprland)
{
	mkdirs(ROOT "/usr/local/bin");
	program(ROOT "/usr/local/bin/bishop-sound", "#!/bin/sh\npipewire &\nsleep 1\nwireplumber &\npipewire-pulse &\nwait\n");
	mkdirs(ROOT "/etc/xdg/autostart");
	put(ROOT "/etc/xdg/autostart/bishop-pipewire.desktop",
	    "[Desktop Entry]\nType=Application\nName=PipeWire\nExec=/usr/local/bin/bishop-sound\nNoDisplay=true\n"
	    "OnlyShowIn=KDE;\n");
	if (hyprland) {
		mkdirs(ROOT "/usr/share/wayland-sessions");
		put(ROOT "/usr/share/wayland-sessions/bishop-hyprland.desktop",
		    "[Desktop Entry]\nName=Hyprland (Bishop)\nComment=Hyprland with sound and Bishop's keyboard\n"
		    "Exec=dbus-run-session /usr/local/bin/bishop-hyprland\nType=Application\nDesktopNames=Hyprland\n");
		program(ROOT "/usr/local/bin/bishop-hyprland", hyprland_start);
	}
}

static void audio_group(void)
{
	char line[1024];
	FILE *f = fopen("/etc/passwd", "r");
	while (f && fgets(line, sizeof line, f)) {
		char *name = strtok(line, ":"), *uid;
		strtok(NULL, ":");
		uid = strtok(NULL, ":");
		if (name && uid && atoi(uid) >= 1000 && atoi(uid) < 65534) {
			char *argv[] = { "usermod", "-a", "-G", "audio,video", name, NULL };
			if (run(argv))
				fprintf(stderr, "bishop-desktop: %s could not join the audio group\n", name);
		}
	}
	if (f)
		fclose(f);
}

static void usage(void)
{
	fprintf(stderr, "usage: bishop-desktop kde|hyprland\n"
			"       bishop-desktop keyboard\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *args[64];
	const char *const *extra;
	int n = 0, i, hyprland;
	if (argc != 2)
		usage();
	if (geteuid())
		die("run it as root");
	if (!strcmp(argv[1], "keyboard")) {
		if (access(ROOT, F_OK) < 0)
			die("no desktop is installed");
		keyboard();
		return 0;
	}
	if (strcmp(argv[1], "kde") && strcmp(argv[1], "hyprland"))
		usage();
	hyprland = argv[1][0] == 'h';
	extra = hyprland ? hypr : kde;
	args[n++] = "bpk";
	args[n++] = "install";
	for (i = 0; common[i]; i++)
		args[n++] = common[i];
	for (i = 0; extra[i]; i++)
		args[n++] = extra[i];
	args[n] = NULL;
	if (run((char *const *)args))
		die("the packages were not installed, nothing else was changed");
	keyboard();
	sessions(hyprland);
	audio_group();
	{
		char *e[] = { "service", "enable", "elogind", NULL }, *s[] = { "service", "enable", "sddm", NULL };
		char *b[] = { "service", "enable", "bluetooth", NULL };
		if (run(e) || run(s))
			die("the login screen could not be enabled");
		if (run(b))
			fprintf(stderr, "bishop-desktop: Bluetooth could not be enabled\n");
	}
	printf("%s is installed. It opens at the next start, or now with: service start sddm\n", hyprland ? "Hyprland" : "KDE Plasma");
	return 0;
}
