#include <account.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char **env;
static int n;

static void put(const char *k, const char *v)
{
	char *s = malloc(strlen(k) + strlen(v) + 2);
	if (!s)
		exit(1);
	sprintf(s, "%s=%s", k, v);
	env[n++] = s;
}

static void keep(const char *k)
{
	char *v = getenv(k);
	if (v)
		put(k, v);
}

int main(int argc, char **argv)
{
	struct timespec pause = { 3, 0 };
	char *user = "root", *cmd = NULL, *shell, pass[256], arg0[64], *base;
	struct passwd *pw;
	static const char *pass_on[] = { "TERM", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "LANG", "LC_ALL", "COLORTERM" };
	int i, full = 0, named = 0;
	account_sane();
	if (!(env = calloc(16, sizeof *env)))
		return 1;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-") || !strcmp(argv[i], "-l"))
			full = 1;
		else if (!strcmp(argv[i], "-c") && i + 1 < argc)
			cmd = argv[++i];
		else if (argv[i][0] != '-' && !named++)
			user = argv[i];
		else {
			fprintf(stderr, "usage: su [-] [-c command] [user]\n");
			return 2;
		}
	}
	if (!account_name_ok(user) || !(pw = getpwnam(user))) {
		fprintf(stderr, "su: no user %s\n", user);
		return 1;
	}
	if (getuid() != 0) {
		int ok;
		if (account_ask("Password: ", pass, sizeof pass) < 0)
			return 1;
		ok = account_check(user, pass);
		memset(pass, 0, sizeof pass);
		if (!ok) {
			nanosleep(&pause, NULL);
			fprintf(stderr, "su: wrong password\n");
			return 1;
		}
	}
	pw = getpwnam(user);
	if (!pw)
		return 1;
	shell = *pw->pw_shell ? pw->pw_shell : "/bin/sh";
	for (i = 0; i < 7; i++)
		keep(pass_on[i]);
	put("PATH", pw->pw_uid ? "/bin:/usr/bin:/var/lib/bpk/bin" : "/bin:/sbin:/usr/bin:/usr/sbin:/var/lib/bpk/bin");
	put("HOME", pw->pw_dir);
	put("USER", pw->pw_name);
	put("LOGNAME", pw->pw_name);
	put("SHELL", shell);
	env[n] = NULL;
	if (account_become(pw) < 0) {
		fprintf(stderr, "su: cannot become %s\n", user);
		return 1;
	}
	if (full && chdir(pw->pw_dir) < 0)
		chdir("/");
	base = strrchr(shell, '/');
	snprintf(arg0, sizeof arg0, "%s%s", full ? "-" : "", base ? base + 1 : shell);
	if (cmd)
		execve(shell, (char *[]){ arg0, "-c", cmd, NULL }, env);
	else
		execve(shell, (char *[]){ arg0, NULL }, env);
	perror(shell);
	return 1;
}
