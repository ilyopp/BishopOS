#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CACHE "/var/cache/bpk"
#define LIST "/var/lib/bpk/reset.list"

static int all, yes;
static char *base[256];
static int nbase;

static int sh(const char *cmd)
{
	int st = system(cmd);
	return st == -1 || !WIFEXITED(st) || WEXITSTATUS(st);
}

static void fail(const char *what)
{
	fprintf(stderr, "bishop-reset: %s\n", what);
	exit(1);
}

static int is_base(const char *name)
{
	int i;
	for (i = 0; i < nbase; i++)
		if (!strcmp(base[i], name))
			return 1;
	return 0;
}

static void load_base(void)
{
	DIR *d = opendir(CACHE);
	struct dirent *e;
	if (!d)
		fail(CACHE ": the packages of the first install are missing");
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name), k;
		char *n;
		int dashes = 0;
		if (l < 5 || strcmp(e->d_name + l - 4, ".bpk"))
			continue;
		if (nbase == 256)
			fail(CACHE ": too many packages");
		n = strdup(e->d_name);
		for (k = l; k > 0 && dashes < 2; k--)
			if (n[k - 1] == '-' && ++dashes == 2)
				n[k - 1] = 0;
		base[nbase++] = n;
	}
	closedir(d);
	if (!nbase)
		fail(CACHE ": the packages of the first install are missing");
}

static int plain(const char *s)
{
	if (!*s || *s == '-')
		return 0;
	for (; *s; s++)
		if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+._@-", *s))
			return 0;
	return 1;
}

static void remove_extra(void)
{
	FILE *f;
	char line[512], cmd[8192];
	size_t len = 0;
	unlink(LIST);
	if (sh("bpk list > " LIST) || !(f = fopen(LIST, "r")))
		fail("bpk cannot be run");
	printf("Removing what was installed later\n");
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, " \t\n")] = 0;
		if (!plain(line) || is_base(line))
			continue;
		if (len && len + strlen(line) + 2 >= sizeof cmd) {
			if (sh(cmd))
				fail("removing the added packages failed");
			len = 0;
		}
		if (!len)
			len = snprintf(cmd, sizeof cmd, "bpk -y delete");
		len += snprintf(cmd + len, sizeof cmd - len, " %s", line);
	}
	fclose(f);
	unlink(LIST);
	if (len && sh(cmd))
		fail("removing the added packages failed");
	sh("rm -rf /var/lib/bpk/roots /var/lib/bpk/bin /var/lib/bpk/downloads");
}

static int kept(const char *name)
{
	static const char *const keep[] = { "fstab", "keymap", "localtime", "passwd", "group", "shadow" };
	static const char *const mine[] = { "hostname", "network.conf", "wifi.conf", "motd", "autologin" };
	size_t i;
	for (i = 0; i < sizeof keep / sizeof *keep; i++)
		if (!strcmp(name, keep[i]))
			return 1;
	for (i = 0; !all && i < sizeof mine / sizeof *mine; i++)
		if (!strcmp(name, mine[i]))
			return 1;
	return 0;
}

static void reset_etc(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char path[4096], to[4096];
	if (!d)
		return;
	while ((e = readdir(d))) {
		struct stat st;
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		if (lstat(path, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			reset_etc(path);
			continue;
		}
		if (l <= 7 || strcmp(e->d_name + l - 7, ".bpknew"))
			continue;
		snprintf(to, sizeof to, "%.*s", (int)(strlen(path) - 7), path);
		e->d_name[l - 7] = 0;
		if (kept(e->d_name))
			unlink(path);
		else if (rename(path, to) < 0)
			fprintf(stderr, "bishop-reset: %s: %s\n", to, strerror(errno));
	}
	closedir(d);
}

static void remove_users(void)
{
	FILE *f = fopen("/etc/passwd", "r");
	char line[512], *names[64];
	int n = 0, i;
	if (!f)
		return;
	while (fgets(line, sizeof line, f) && n < 64) {
		char *uid = strchr(line, ':');
		if (!uid || !(uid = strchr(uid + 1, ':')))
			continue;
		*strchr(line, ':') = 0;
		if (plain(line) && atoi(uid + 1) >= 1000 && atoi(uid + 1) < 65530)
			names[n++] = strdup(line);
	}
	fclose(f);
	for (i = 0; i < n; i++) {
		char cmd[300];
		snprintf(cmd, sizeof cmd, all ? "userdel -r '%s'" : "userdel '%s'", names[i]);
		printf("Removing the user %s%s\n", names[i], all ? " and the files" : " (the files in /home stay)");
		sh(cmd);
	}
}

int main(int argc, char **argv)
{
	char answer[32];
	int i;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--all"))
			all = 1;
		else if (!strcmp(argv[i], "-y"))
			yes = 1;
		else {
			fprintf(stderr, "usage: bishop-reset [--all] [-y]\n"
					"  put Bishop back as it was just after the install, then restart;\n"
					"  the files in /home, the computer name and the saved networks stay, --all removes them too\n");
			return 2;
		}
	}
	if (geteuid())
		fail("run it as root (doas bishop-reset)");
	load_base();
	printf("This puts Bishop back as it was just after the install:\n"
	       "  every package added since is removed (Bishop, Debian, Arch, Alpine, AUR),\n"
	       "  the settings in /etc go back to their first values, the users added are removed,\n"
	       "%s"
	       "  then the computer restarts.\n",
	       all ? "  and EVERYTHING in /home and /root, the computer name and the saved networks are erased,\n"
		   : "  the files in /home, the computer name, the keyboard and the saved networks stay,\n");
	if (!yes) {
		printf("Type reset to continue: ");
		fflush(stdout);
		if (!fgets(answer, sizeof answer, stdin) || strcmp(answer, "reset\n")) {
			printf("Nothing was changed.\n");
			return 1;
		}
	}
	printf("Putting back the system\n");
	if (sh("bpk -f -y install " CACHE "/*.bpk"))
		fail("reinstalling the system failed, nothing was removed");
	remove_extra();
	remove_users();
	reset_etc("/etc");
	if (all)
		sh("rm -rf /home/* /root/* /root/.[!.]* /etc/wifi.conf /etc/network.conf");
	sh("rm -rf /tmp/* /var/tmp/*");
	sync();
	printf("Done. Restarting.\n");
	return sh("reboot");
}
