#include <account.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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

int main(void)
{
	struct timespec pause = { 3, 0 };
	char name[64], pass[256], arg0[64], rundir[32], *term = getenv("TERM"), *shell, *base;
	struct passwd *pw = NULL;
	struct stat st;
	int tries, n = 0, automatic;
	account_sane();
	automatic = autologin(name, sizeof name);
	for (tries = 0; !automatic && tries < 3; tries++) {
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
	if (!pw && !automatic)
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
	env[n] = NULL;
	motd();
	base = strrchr(shell, '/');
	snprintf(arg0, sizeof arg0, "-%s", base ? base + 1 : shell);
	execve(shell, (char *[]){ arg0, NULL }, env);
	perror(shell);
	return 1;
}
