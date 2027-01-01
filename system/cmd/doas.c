#include <account.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CONF "/etc/doas.conf"
#define STAMPS "/run/doas"
#define PERSIST 300
#define SAFE_PATH "/bin:/sbin:/usr/bin:/usr/sbin:/var/lib/bpk/bin"

static gid_t groups[256];
static int ngroups;

static int is_me(const char *who, const struct passwd *me)
{
	struct group *g;
	int i;
	if (*who != ':')
		return !strcmp(who, me->pw_name);
	if (!(g = getgrnam(who + 1)))
		return 0;
	for (i = 0; i < ngroups; i++)
		if (groups[i] == g->gr_gid)
			return 1;
	return 0;
}

static int allowed(const struct passwd *me, const char *target, const char *cmd, int *nopass, int *persist)
{
	FILE *f = fopen(CONF, "r");
	struct stat st;
	char line[512];
	int ok = 0, no = 0;
	if (!f || fstat(fileno(f), &st) < 0 || st.st_uid || (st.st_mode & 022)) {
		fprintf(stderr, "doas: %s is missing or writable by others\n", CONF);
		exit(1);
	}
	while (fgets(line, sizeof line, f)) {
		char *w[16], *p = line;
		int n = 0, i = 1, permit, np = 0, ps = 0;
		const char *as = "root", *only = NULL;
		if (!strchr(line, '\n') && !feof(f)) {
			fprintf(stderr, "doas: %s: line %d is too long, refused\n", CONF, no + 1);
			exit(1);
		}
		line[strcspn(line, "#\r\n")] = 0;
		while ((p = strtok(n ? NULL : line, " \t"))) {
			if (n == 16) {
				fprintf(stderr, "doas: %s: line %d is too long, refused\n", CONF, no + 1);
				exit(1);
			}
			w[n++] = p;
		}
		if (!n)
			continue;
		if (strcmp(w[0], "permit") && strcmp(w[0], "deny")) {
			fprintf(stderr, "doas: %s: line %d not understood, refused\n", CONF, ++no);
			exit(1);
		}
		no++;
		permit = !strcmp(w[0], "permit");
		for (; i < n && (!strcmp(w[i], "nopass") || !strcmp(w[i], "persist")); i++)
			*(w[i][0] == 'n' ? &np : &ps) = 1;
		if (i >= n) {
			fprintf(stderr, "doas: %s: line %d names nobody, refused\n", CONF, no);
			exit(1);
		}
		if (!is_me(w[i++], me))
			continue;
		for (; i + 1 < n; i += 2)
			if (!strcmp(w[i], "as"))
				as = w[i + 1];
			else if (!strcmp(w[i], "cmd"))
				only = w[i + 1];
			else
				break;
		if (i != n) {
			fprintf(stderr, "doas: %s: line %d not understood, refused\n", CONF, no);
			exit(1);
		}
		if (strcmp(as, target) || (only && (!cmd || strcmp(only, cmd))))
			continue;
		ok = permit;
		*nopass = np;
		*persist = ps;
	}
	fclose(f);
	return ok;
}

static char *stamp_path(uid_t uid)
{
	static char path[128];
	struct stat st;
	if (fstat(0, &st) < 0 || !S_ISCHR(st.st_mode))
		return NULL;
	{
		char stat_path[64], buf[1024], *p;
		int fd, k;
		ssize_t r;
		pid_t sid = getsid(0);
		snprintf(stat_path, sizeof stat_path, "/proc/%d/stat", (int)sid);
		if ((fd = open(stat_path, O_RDONLY | O_CLOEXEC)) < 0)
			return NULL;
		r = read(fd, buf, sizeof buf - 1);
		close(fd);
		if (r <= 0)
			return NULL;
		buf[r] = 0;
		p = strrchr(buf, ')');
		for (k = 0; k < 20 && p; k++)
			p = strchr(p + 1, ' ');
		if (!p)
			return NULL;
		snprintf(path, sizeof path, STAMPS "/%u-%d-%llu-%lu", uid, (int)sid, strtoull(p + 1, NULL, 10),
			 (unsigned long)st.st_rdev);
	}
	return path;
}

static int stamp_fresh(const char *path)
{
	struct stat st;
	time_t now = time(NULL);
	return path && lstat(path, &st) == 0 && S_ISREG(st.st_mode) && !st.st_uid && (time_t)st.st_mtime <= now &&
	       now - st.st_mtime < (time_t)PERSIST;
}

static void stamp_touch(const char *path)
{
	int fd;
	struct stat st;
	if (!path)
		return;
	if (mkdir(STAMPS, 0700) < 0 && errno != EEXIST)
		return;
	if (lstat(STAMPS, &st) < 0 || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 077))
		return;
	unlink(path);
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd >= 0)
		close(fd);
}

static char *find(const char *cmd)
{
	static char path[4096];
	const char *p = SAFE_PATH;
	if (strchr(cmd, '/'))
		return (char *)cmd;
	while (*p) {
		size_t l = strcspn(p, ":");
		snprintf(path, sizeof path, "%.*s/%s", (int)l, p, cmd);
		if (access(path, X_OK) == 0)
			return path;
		p += l + !!p[l];
	}
	return NULL;
}

int main(int argc, char **argv)
{
	static const char *keep[] = { "TERM", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "LANG", "LC_ALL", "COLORTERM" };
	struct timespec pause = { 3, 0 };
	char *target = "root", me_name[64], pass[256], **env, *path, *stamp;
	struct passwd *me, *pw;
	int i, n = 0, shell = 0, nowait = 0, nopass = 0, persist = 0, asked = 0;
	account_sane();
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		} else if (!strcmp(argv[i], "-u") && i + 1 < argc)
			target = argv[++i];
		else if (!strcmp(argv[i], "-s"))
			shell = 1;
		else if (!strcmp(argv[i], "-n"))
			nowait = 1;
		else
			break;
	}
	if (shell == (i < argc)) {
		fprintf(stderr, "usage: doas [-n] [-u user] command [args] | doas [-n] [-u user] -s\n");
		return 2;
	}
	if (!(me = getpwuid(getuid()))) {
		fprintf(stderr, "doas: who are you?\n");
		return 1;
	}
	snprintf(me_name, sizeof me_name, "%s", me->pw_name);
	ngroups = 256;
	if (getgrouplist(me_name, me->pw_gid, groups, &ngroups) < 0)
		ngroups = 256;
	if (getuid() != 0 && !allowed(me, target, shell ? NULL : argv[i], &nopass, &persist)) {
		fprintf(stderr, "doas: %s may not run this as %s\n", me_name, target);
		return 1;
	}
	stamp = persist ? stamp_path(getuid()) : NULL;
	if (getuid() != 0 && !nopass && !stamp_fresh(stamp)) {
		int ok;
		char prompt[96];
		if (nowait) {
			fprintf(stderr, "doas: a password is needed\n");
			return 1;
		}
		snprintf(prompt, sizeof prompt, "doas (%s) password: ", me_name);
		if (account_ask(prompt, pass, sizeof pass) < 0)
			return 1;
		ok = account_check(me_name, pass);
		memset(pass, 0, sizeof pass);
		if (!ok) {
			nanosleep(&pause, NULL);
			fprintf(stderr, "doas: wrong password\n");
			return 1;
		}
		asked = 1;
	}
	if (persist && asked)
		stamp_touch(stamp);
	if (!account_name_ok(target) || !(pw = getpwnam(target))) {
		fprintf(stderr, "doas: no user %s\n", target);
		return 1;
	}
	if (!(env = calloc(16, sizeof *env)))
		return 1;
	{
		int k;
		n = 0;
		for (k = 0; k < 7; k++) {
			char *v = getenv(keep[k]);
			if (v && (env[n] = malloc(strlen(keep[k]) + strlen(v) + 2)))
				sprintf(env[n++], "%s=%s", keep[k], v);
		}
	}
#define PUT(k, v) ((env[n] = malloc(strlen(k) + strlen(v) + 2)) ? sprintf(env[n++], "%s=%s", k, v) : 0)
	PUT("HOME", pw->pw_dir);
	PUT("USER", pw->pw_name);
	PUT("LOGNAME", pw->pw_name);
	PUT("SHELL", *pw->pw_shell ? pw->pw_shell : "/bin/sh");
	PUT("PATH", SAFE_PATH);
	PUT("DOAS_USER", me_name);
	env[n] = NULL;
	if (account_become(pw) < 0) {
		fprintf(stderr, "doas: cannot become %s\n", target);
		return 1;
	}
	if (shell) {
		char *sh = *pw->pw_shell ? pw->pw_shell : "/bin/sh";
		execve(sh, (char *[]){ sh, NULL }, env);
		perror(sh);
		return 1;
	}
	if (!(path = find(argv[i]))) {
		fprintf(stderr, "doas: %s: command not found\n", argv[i]);
		return 127;
	}
	execve(path, argv + i, env);
	fprintf(stderr, "doas: %s: %s\n", argv[i], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
