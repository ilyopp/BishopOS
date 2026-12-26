#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DIR_SVC "/etc/svc"
#define ENABLED DIR_SVC "/enabled"
#define ROOTS "/var/lib/bpk/roots"
#define RUN "/run/svc"
#define CTL RUN "/ctl"
#define LOCK RUN "/lock"
#define LOGS "/var/log/svc"
#define MAX 64

static const char prelude[] =
	"ebegin() { :; }; eend() { return ${1:-0}; }; vebegin() { :; }; veend() { return ${1:-0}; }\n"
	"einfo() { echo \"$*\" >&2; }; veinfo() { :; }; ewarn() { echo \"$*\" >&2; }; eerror() { echo \"$*\" >&2; }\n"
	"yesno() { case \"$1\" in [Yy][Ee][Ss]|[Tt][Rr][Uu][Ee]|[Oo][Nn]|1) return 0;; esac; return 1; }\n"
	"need() { echo \"need $*\"; }; use() { :; }; want() { :; }; after() { :; }; before() { echo \"before $*\"; }\n"
	"provide() { echo \"provide $*\"; }; keyword() { :; }; config() { :; }; depend() { :; }; start_pre() { :; }\n"
	"checkpath() { t=f m= o=; while [ $# -gt 0 ]; do case \"$1\" in\n"
	"-d|-D|--directory) t=d;; -f|-F|--file) t=f;; -m|--mode) m=$2; shift;; -o|--owner) o=$2; shift;; -*) ;;\n"
	"*) if [ $t = d ]; then mkdir -p \"$1\"; else [ -e \"$1\" ] || : > \"$1\"; fi\n"
	"[ -n \"$m\" ] && chmod \"$m\" \"$1\"; [ -n \"$o\" ] && chown \"$o\" \"$1\";; esac; shift; done; }\n";

static const char launch[] =
	"start_pre || exit\n"
	"[ -n \"$directory\" ] && cd \"$directory\"\n"
	"if [ -z \"$command\" ]; then start; exit; fi\n"
	"if [ -n \"$command_user\" ]; then exec su -s /bin/sh -c \"exec $command $command_args\" \"${command_user%%:*}\"; fi\n"
	"eval \"exec \\\"\\$command\\\" $command_args\"";

static const char *const bishop_does[] = { "binfmt", "bootmisc", "cgroups", "consolefont", "devfs", "dmesg", "firstboot",
	"fsck", "hostname", "hwclock", "keymaps", "killprocs", "local", "localmount", "loopback", "modloop", "modules", "mount-ro",
	"mtab", "net", "net-online", "netmount", "networking", "numlock", "osclock", "procfs", "root", "save-keymaps",
	"savecache", "seedrng", "swap", "swclock", "sysctl", "sysfs", "sysv-initctl", "termencoding", "udev", "udev-postmount",
	"udev-settle", "udev-trigger", "urandom", "functions.sh", "s6-svscan" };

static int done_by_bishop(const char *name)
{
	size_t i;
	for (i = 0; i < sizeof bishop_does / sizeof *bishop_does; i++)
		if (!strcmp(name, bishop_does[i]))
			return 1;
	return 0;
}

struct svc {
	char name[64], src[64];
	pid_t pid, forked;
	int want, starting, quick;
	time_t started, retry;
	char ready[128];
};

static struct svc svcs[MAX];
static int nsvc;
static volatile sig_atomic_t quit;

static void die(const char *msg, ...)
{
	va_list ap;
	va_start(ap, msg);
	fprintf(stderr, "service: ");
	vfprintf(stderr, msg, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(1);
}

static int valid(const char *name)
{
	size_t n = strlen(name);
	const char *p;
	if (!n || n >= 64 || *name == '.' || *name == '-' || !strcmp(name, "ctl") || !strcmp(name, "lock") ||
	    !strcmp(name, "enabled") || (n > 4 && !strcmp(name + n - 4, ".new")))
		return 0;
	for (p = name; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("._@+-", *p)))
			return 0;
	return 1;
}

static int find_script(const char *name, char *src, char *path, size_t n)
{
	DIR *d;
	struct dirent *e;
	struct stat st;
	*src = 0;
	snprintf(path, n, DIR_SVC "/%s", name);
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
		return 0;
	if (done_by_bishop(name) || !(d = opendir(ROOTS)))
		return -1;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, n, ROOTS "/%s/etc/init.d/%s", e->d_name, name);
		if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
			snprintf(src, 64, "%s", e->d_name);
			snprintf(path, n, "/etc/init.d/%s", name);
			closedir(d);
			return 0;
		}
	}
	closedir(d);
	return -1;
}

static pid_t run_script(const char *name, const char *src, const char *path, const char *action, int out, int err)
{
	char *body;
	size_t len = sizeof prelude + strlen(path) * 2 + strlen(name) * 4 + strlen(action) + 200;
	pid_t pid;
	if (!(body = malloc(len)))
		return -1;
	snprintf(body, len, "%sRC_SVCNAME='%s' SVCNAME='%s'\n[ -r '/etc/conf.d/%s' ] && . '/etc/conf.d/%s'\n. '%s'\n%s\n", prelude,
		 name, name, name, name, path, action);
	if ((pid = fork()) == 0) {
		int null = open("/dev/null", O_RDWR);
		setsid();
		dup2(null, 0);
		dup2(out, 1);
		dup2(err < 0 ? null : err, 2);
		if (*src) {
			char *a[] = { "bpk", "run", (char *)src, "/bin/sh", "-c", body, NULL };
			execvp(a[0], a);
		} else {
			char *a[] = { "sh", "-c", body, NULL };
			execvp(a[0], a);
		}
		_exit(127);
	}
	free(body);
	return pid;
}

static int ask_script(const char *name, const char *src, const char *path, const char *action, char *out, size_t n)
{
	int p[2], len = 0, ms;
	pid_t pid;
	if (pipe(p) < 0)
		return -1;
	pid = run_script(name, src, path, action, p[1], -1);
	close(p[1]);
	for (ms = 0; pid > 0 && ms < 5000 && (size_t)len < n - 1;) {
		struct pollfd q = { p[0], POLLIN, 0 };
		ssize_t r;
		if (poll(&q, 1, 100) <= 0) {
			ms += 100;
			continue;
		}
		if ((r = read(p[0], out + len, n - 1 - len)) <= 0)
			break;
		len += r;
	}
	out[len] = 0;
	close(p[0]);
	if (pid > 0) {
		kill(-pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}
	return pid > 0 ? 0 : -1;
}

static void put_state(const char *name, const char *fmt, ...)
{
	char path[128], tmp[136];
	va_list ap;
	FILE *f;
	snprintf(path, sizeof path, RUN "/%s", name);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	if (!(f = fopen(tmp, "w")))
		return;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
	rename(tmp, path);
}

static struct svc *get(const char *name)
{
	int i;
	for (i = 0; i < nsvc; i++)
		if (!strcmp(svcs[i].name, name))
			return &svcs[i];
	if (nsvc == MAX)
		return NULL;
	memset(&svcs[nsvc], 0, sizeof *svcs);
	snprintf(svcs[nsvc].name, sizeof svcs[nsvc].name, "%s", name);
	return &svcs[nsvc++];
}

static int up(const struct svc *s)
{
	return s->pid > 0 || (s->forked > 0 && kill(s->forked, 0) == 0);
}

static void start(const char *name, int depth);
static void reaped(pid_t pid, int status);

static void start_before(const char *name, const char *provides, int depth)
{
	char line[256], src[64], path[512], deps[4096], *l, *w, *save, *save2;
	FILE *f = fopen(ENABLED, "r");
	while (f && fgets(line, sizeof line, f)) {
		struct svc *e;
		int hit = 0;
		line[strcspn(line, " \t\n#")] = 0;
		if (!valid(line) || !strcmp(line, name) || !(e = get(line)) || e->starting || up(e) ||
		    find_script(line, src, path, sizeof path) < 0 || ask_script(line, src, path, "depend", deps, sizeof deps) < 0)
			continue;
		for (l = strtok_r(deps, "\n", &save); l && !hit; l = strtok_r(NULL, "\n", &save))
			if (!strncmp(l, "before ", 7))
				for (w = strtok_r(l + 7, " \t", &save2); w && !hit; w = strtok_r(NULL, " \t", &save2)) {
					char word[80];
					snprintf(word, sizeof word, " %s ", w);
					hit = !strcmp(w, "*") || strstr(provides, word) != NULL;
				}
		if (hit)
			start(line, depth + 1);
	}
	if (f)
		fclose(f);
}

static void settle(struct svc *s)
{
	int i;
	for (i = 0; s->pid > 0 && i < 300; i++) {
		struct timespec t = { 0, 10000000 };
		int status;
		if (*s->ready && access(s->ready, F_OK) == 0)
			return;
		if (waitpid(s->pid, &status, WNOHANG) == s->pid) {
			reaped(s->pid, status);
			return;
		}
		nanosleep(&t, NULL);
	}
}

static void start(const char *name, int depth)
{
	char src[64], path[512], log[128], deps[4096], *line, *w, *save, *save2;
	struct svc *s = get(name);
	int fd;
	if (s && depth && up(s) && *s->ready)
		settle(s);
	if (!s || s->starting || up(s) || depth > 8 || find_script(name, src, path, sizeof path) < 0)
		return;
	s->starting = 1;
	*s->ready = 0;
	if (ask_script(name, src, path, "depend; echo; echo \"ready $ready\"", deps, sizeof deps) == 0) {
		char provides[512];
		snprintf(provides, sizeof provides, " %s ", name);
		for (line = deps; (line = strstr(line, "provide ")); line += 8)
			if (line == deps || line[-1] == '\n') {
				size_t n = strlen(provides), len = strcspn(line + 8, "\n");
				if (n + len + 2 < sizeof provides)
					snprintf(provides + n, sizeof provides - n, "%.*s ", (int)len, line + 8);
			}
		for (line = strtok_r(deps, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
			if (!*src && !strncmp(line, "ready /", 7) && strlen(line + 6) < sizeof s->ready)
				strcpy(s->ready, line + 6);
			else if (!strncmp(line, "need ", 5))
				for (w = strtok_r(line + 5, " \t", &save2); w; w = strtok_r(NULL, " \t", &save2))
					if (valid(w))
						start(w, depth + 1);
		start_before(name, provides, depth);
	}
	s->starting = 0;
	if (up(s))
		return;
	snprintf(log, sizeof log, LOGS "/%s.log", name);
	if ((fd = open(log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600)) < 0)
		fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
	snprintf(s->src, sizeof s->src, "%s", src);
	s->want = 1;
	s->forked = 0;
	s->started = time(NULL);
	s->pid = run_script(name, src, path, launch, fd, fd);
	close(fd);
	put_state(name, s->pid > 0 ? "running %d" : "failed", (int)s->pid);
	if (depth)
		settle(s);
}

static void stop(struct svc *s)
{
	int i;
	s->want = 0;
	s->retry = 0;
	if (s->pid > 0)
		kill(-s->pid, SIGTERM);
	if (s->forked > 0)
		kill(s->forked, SIGTERM);
	for (i = 0; i < 50 && up(s); i++) {
		struct timespec t = { 0, 100000000 };
		if (s->pid > 0 && waitpid(s->pid, NULL, WNOHANG) == s->pid)
			s->pid = 0;
		nanosleep(&t, NULL);
	}
	if (s->pid > 0)
		kill(-s->pid, SIGKILL);
	if (s->forked > 0 && kill(s->forked, 0) == 0)
		kill(s->forked, SIGKILL);
	s->pid = s->forked = 0;
	put_state(s->name, "stopped");
}

static pid_t read_pidfile(const struct svc *s)
{
	char path[512], line[32], pf[300], spath[512], src[64];
	struct stat st;
	FILE *f;
	pid_t pid = 0;
	if (find_script(s->name, src, spath, sizeof spath) < 0 || ask_script(s->name, src, spath, "echo \"$pidfile\"", pf, sizeof pf) < 0)
		return 0;
	pf[strcspn(pf, "\n")] = 0;
	if (*pf != '/' || strstr(pf, ".."))
		return 0;
	if (*s->src)
		snprintf(path, sizeof path, ROOTS "/%s%s", s->src, pf);
	else
		snprintf(path, sizeof path, "%s", pf);
	if (!(f = fopen(path, "r")))
		return 0;
	if (fstat(fileno(f), &st) == 0 && st.st_uid == 0 && fgets(line, sizeof line, f))
		pid = atoi(line);
	fclose(f);
	return pid > 1 && kill(pid, 0) == 0 ? pid : 0;
}

static void quick_exit(struct svc *s)
{
	s->quick = time(NULL) - s->started < 10 ? s->quick + 1 : 0;
	if (s->quick >= 5) {
		s->want = 0;
		put_state(s->name, "failed (stopped after 5 quick exits, see " LOGS "/%s.log)", s->name);
	} else {
		s->retry = time(NULL) + s->quick;
		put_state(s->name, "restarting");
	}
}

static void reaped(pid_t pid, int status)
{
	int i, tries;
	for (i = 0; i < nsvc; i++) {
		struct svc *s = &svcs[i];
		if (s->pid != pid)
			continue;
		s->pid = 0;
		if (!s->want)
			return;
		if (WIFEXITED(status) && !WEXITSTATUS(status)) {
			for (tries = 0; tries < 3 && !(s->forked = read_pidfile(s)); tries++)
				sleep(1);
			if (s->forked)
				put_state(s->name, "running %d", (int)s->forked);
			else {
				s->want = 0;
				put_state(s->name, "done");
			}
			return;
		}
		quick_exit(s);
		return;
	}
}

static void command(char *line)
{
	char *verb = strtok(line, " "), *name = strtok(NULL, " ");
	struct svc *s;
	if (!verb || !name || !valid(name) || !(s = get(name)))
		return;
	if (!strcmp(verb, "stop") || !strcmp(verb, "restart"))
		stop(s);
	if (!strcmp(verb, "start") || !strcmp(verb, "restart")) {
		s->quick = 0;
		start(name, 0);
	}
}

static void on_term(int sig)
{
	(void)sig;
	quit = 1;
}

static void daemon_loop(int fd)
{
	char buf[1024], line[256];
	size_t have = 0;
	FILE *f;
	int i;
	struct sigaction sa = { 0 };
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	setenv("LANG", "C.UTF-8", 1);
	setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
	if ((f = fopen(ENABLED, "r"))) {
		while (fgets(line, sizeof line, f)) {
			line[strcspn(line, " \t\n#")] = 0;
			if (valid(line))
				start(line, 0);
		}
		fclose(f);
	}
	while (!quit) {
		struct pollfd p = { fd, POLLIN, 0 };
		int status;
		pid_t pid;
		if (poll(&p, 1, 1000) > 0 && (p.revents & POLLIN)) {
			ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
			char *nl;
			if (n > 0)
				have += n;
			while ((nl = memchr(buf, '\n', have))) {
				size_t len = nl - buf;
				if (len < sizeof line) {
					memcpy(line, buf, len);
					line[len] = 0;
					command(line);
				}
				memmove(buf, nl + 1, have - len - 1);
				have -= len + 1;
			}
			if (have == sizeof buf - 1)
				have = 0;
		}
		while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
			reaped(pid, status);
		for (i = 0; i < nsvc; i++) {
			struct svc *s = &svcs[i];
			if (s->forked > 0 && kill(s->forked, 0) < 0) {
				s->forked = 0;
				if (s->want)
					quick_exit(s);
			}
			if (s->want && !up(s) && s->retry && time(NULL) >= s->retry) {
				s->retry = 0;
				start(s->name, 0);
			}
		}
	}
	for (i = nsvc - 1; i >= 0; i--)
		if (up(&svcs[i]))
			stop(&svcs[i]);
	unlink(CTL);
	exit(0);
}

static void start_daemon(void)
{
	int lock, fd, null;
	pid_t pid;
	if (geteuid())
		die("run it as root");
	mkdir(RUN, 0755);
	mkdir("/var/log", 0755);
	mkdir(LOGS, 0700);
	if ((lock = open(LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0600)) < 0)
		die(LOCK ": %s", strerror(errno));
	if (flock(lock, LOCK_EX | LOCK_NB) < 0)
		die("the service manager is already running");
	unlink(CTL);
	if (mkfifo(CTL, 0600) < 0 || (fd = open(CTL, O_RDWR | O_CLOEXEC)) < 0)
		die(CTL ": %s", strerror(errno));
	if ((pid = fork()) < 0)
		die("fork: %s", strerror(errno));
	if (pid)
		exit(0);
	setsid();
	chdir("/");
	if ((null = open("/dev/null", O_RDWR)) >= 0) {
		dup2(null, 0);
		dup2(null, 1);
		dup2(null, 2);
		if (null > 2)
			close(null);
	}
	daemon_loop(fd);
}

static int enabled(const char *name)
{
	char line[256];
	FILE *f = fopen(ENABLED, "r");
	int found = 0;
	while (f && !found && fgets(line, sizeof line, f)) {
		line[strcspn(line, " \t\n#")] = 0;
		found = !strcmp(line, name);
	}
	if (f)
		fclose(f);
	return found;
}

static void set_enabled(const char *name, int on)
{
	char line[256];
	FILE *in, *out;
	mkdir(DIR_SVC, 0755);
	if (!(out = fopen(ENABLED ".new", "w")))
		die(ENABLED ": %s", strerror(errno));
	if ((in = fopen(ENABLED, "r"))) {
		while (fgets(line, sizeof line, in)) {
			char word[256];
			snprintf(word, sizeof word, "%s", line);
			word[strcspn(word, " \t\n#")] = 0;
			if (strcmp(word, name))
				fputs(line, out);
		}
		fclose(in);
	}
	if (on)
		fprintf(out, "%s\n", name);
	if (fclose(out) || rename(ENABLED ".new", ENABLED) < 0)
		die(ENABLED ": %s", strerror(errno));
}

static void state(const char *name, char *buf, size_t n)
{
	char path[128];
	FILE *f;
	snprintf(path, sizeof path, RUN "/%s", name);
	snprintf(buf, n, "stopped");
	if ((f = fopen(path, "r"))) {
		if (fgets(buf, n, f))
			buf[strcspn(buf, "\n")] = 0;
		fclose(f);
	}
}

static void list_dir(const char *dir, const char *src)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char st[128];
	while (d && (e = readdir(d))) {
		if (!valid(e->d_name) || (*src && done_by_bishop(e->d_name)))
			continue;
		state(e->d_name, st, sizeof st);
		printf("%-20s %-8s %-8s %s\n", e->d_name, *src ? src : "bishop", enabled(e->d_name) ? "enabled" : "-", st);
	}
	if (d)
		closedir(d);
}

static void list(void)
{
	DIR *d = opendir(ROOTS);
	struct dirent *e;
	char path[512];
	list_dir(DIR_SVC, "");
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, ROOTS "/%s/etc/init.d", e->d_name);
		list_dir(path, e->d_name);
	}
	if (d)
		closedir(d);
}

static void ask(const char *verb, const char *name)
{
	char st[128], before[128];
	int fd, i;
	FILE *f;
	if ((fd = open(CTL, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
		die("the service manager is not running (start it with: service daemon)");
	state(name, before, sizeof before);
	if (!strcmp(verb, "start") && !strncmp(before, "running", 7)) {
		close(fd);
		printf("%s: %s\n", name, before);
		return;
	}
	if (!(f = fdopen(fd, "w")) || fprintf(f, "%s %s\n", verb, name) < 0 || fclose(f))
		die(CTL ": %s", strerror(errno));
	for (i = 0; i < 100; i++) {
		struct timespec t = { 0, 100000000 };
		nanosleep(&t, NULL);
		state(name, st, sizeof st);
		if (strcmp(st, before) && strcmp(st, "restarting") && !(strcmp(verb, "restart") == 0 && !strcmp(st, "stopped")))
			break;
	}
	printf("%s: %s\n", name, st);
}

static void usage(void)
{
	fprintf(stderr, "usage: service start|stop|restart|status|enable|disable NAME\n"
			"       service list\n"
			"       service daemon\n");
	exit(2);
}

int main(int argc, char **argv)
{
	char src[64], path[512], st[128];
	if (argc == 2 && !strcmp(argv[1], "list")) {
		list();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "daemon"))
		start_daemon();
	if (argc != 3)
		usage();
	if (!valid(argv[2]))
		die("%s: not a service name", argv[2]);
	if (!strcmp(argv[1], "status")) {
		state(argv[2], st, sizeof st);
		printf("%s: %s%s\n", argv[2], st, enabled(argv[2]) ? ", enabled" : "");
		return 0;
	}
	if (geteuid())
		die("run it as root");
	if (find_script(argv[2], src, path, sizeof path) < 0 && strcmp(argv[1], "stop") && strcmp(argv[1], "disable"))
		die("%s: no such service in " DIR_SVC " or in a source's /etc/init.d", argv[2]);
	if (!strcmp(argv[1], "enable") || !strcmp(argv[1], "disable")) {
		set_enabled(argv[2], argv[1][0] == 'e');
		printf("%s %s at boot\n", argv[2], argv[1][0] == 'e' ? "starts" : "no longer starts");
		return 0;
	}
	if (strcmp(argv[1], "start") && strcmp(argv[1], "stop") && strcmp(argv[1], "restart"))
		usage();
	ask(argv[1], argv[2]);
	return 0;
}
