#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include "source.h"

static const char *const bindirs[] = { "usr/bin", "bin", "usr/sbin", "sbin", "usr/local/bin" };
static const char *const hostdirs[] = { "dev", "proc", "sys", "tmp", "home", "root", "mnt", "media", "boot", "srv" };
static const char *const hostetc[] = { "passwd", "group", "resolv.conf", "hosts", "hostname", "localtime", "os-release" };

static const char *third_field(const char *s)
{
	int i;
	for (i = 0; i < 2; i++) {
		s += strcspn(s, ":\n");
		if (*s != ':')
			return NULL;
		s++;
	}
	return s;
}

static int same_id(const char *a, const char *b)
{
	const char *x = third_field(a), *y = third_field(b);
	size_t n;
	if (!x || !y)
		return 0;
	n = strcspn(x, ":\n");
	return n && n == strcspn(y, ":\n") && !strncmp(x, y, n);
}

static int merge_ids(const char *host, const char *mine)
{
	char *h = read_file(host), *m, *line, *next;
	struct stat st;
	int fd, bad = 0;
	if (!h)
		return -1;
	if ((lstat(mine, &st) == 0 && !S_ISREG(st.st_mode)) ||
	    (fd = open(mine, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644)) < 0) {
		free(h);
		return -1;
	}
	m = read_file(mine);
	if (m && *m && m[strlen(m) - 1] != '\n' && write(fd, "\n", 1) != 1)
		bad = 1;
	for (line = h; *line; line = next) {
		size_t n = strcspn(line, ":\n");
		const char *q;
		int found = 0;
		next = line + strcspn(line, "\n");
		if (*next)
			next++;
		if (line[n] != ':')
			continue;
		for (q = m; q && *q && !found; q += strcspn(q, "\n"), q += *q == '\n')
			found = !strncmp(q, line, n + 1) || same_id(q, line);
		if (!found && write(fd, line, next - line) != next - line)
			bad = 1;
	}
	if (close(fd) < 0)
		bad = 1;
	free(m);
	free(h);
	return bad ? -1 : 0;
}

static void merge_shadow(const char *root, const char *etc)
{
	char *mine = read_file("/etc/shadow"), *theirs, *line, *next, *tmp = fmt("%s/.shadow", root), *to = fmt("%s/shadow", etc);
	struct stat st;
	int fd;
	theirs = lstat(to, &st) == 0 && S_ISREG(st.st_mode) ? read_file(to) : NULL;
	if (mine && (fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)) >= 0) {
		int bad = write(fd, mine, strlen(mine)) != (ssize_t)strlen(mine);
		if (*mine && mine[strlen(mine) - 1] != '\n')
			bad |= write(fd, "\n", 1) != 1;
		for (line = theirs; line && *line; line = next) {
			size_t n = strcspn(line, ":\n");
			const char *q;
			int found = 0;
			next = line + strcspn(line, "\n");
			if (*next)
				next++;
			if (line[n] != ':')
				continue;
			for (q = mine; *q && !found; q += strcspn(q, "\n"), q += *q == '\n')
				found = !strncmp(q, line, n + 1);
			if (!found)
				bad |= write(fd, line, next - line) != next - line;
		}
		if (!close(fd) && !bad && lstat(to, &st) == 0 && S_ISREG(st.st_mode) && mount(tmp, to, NULL, MS_BIND, NULL) == 0)
			mount(NULL, to, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL);
		unlink(tmp);
	}
	free(mine);
	free(theirs);
	free(tmp);
	free(to);
}

static int run_shared(void)
{
	struct stat a, b;
	return stat("/run", &a) == 0 && stat("/run/host", &b) == 0 && S_ISDIR(b.st_mode) && a.st_dev != b.st_dev;
}

static void private_but_run(void)
{
	char line[4096];
	FILE *f = fopen("/proc/self/mountinfo", "r");
	int ok = 0;
	while (f && fgets(line, sizeof line, f)) {
		char *p = line, *end, dir[4096];
		size_t i, n = 0;
		for (i = 0; i < 4 && p; i++)
			if ((p = strchr(p, ' ')))
				p++;
		if (!p || !(end = strchr(p, ' ')))
			continue;
		for (; p < end && n < sizeof dir - 1; p++) {
			if (*p == '\\' && end - p >= 4) {
				dir[n++] = (char)((p[1] - '0') * 64 + (p[2] - '0') * 8 + (p[3] - '0'));
				p += 3;
			} else
				dir[n++] = *p;
		}
		dir[n] = 0;
		if (!strcmp(dir, "/run") || (!strncmp(dir, "/run/", 5) && strcmp(dir, "/run/host") && strncmp(dir, "/run/host/", 10)))
			continue;
		mount(NULL, dir, NULL, MS_PRIVATE, NULL);
		ok = 1;
	}
	if (f)
		fclose(f);
	if (!ok && mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) < 0)
		die("cannot open a private view: %s", strerror(errno));
}

static char *view_root(const struct source *s)
{
	return fmt("%s/var/lib/bpk/roots/%s", root, s->name);
}

static void put_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0 || write(fd, text, strlen(text)) < 0)
		die("%s: %s", path, strerror(errno));
	close(fd);
}

static void bind(const char *src, const char *dst, unsigned long rec)
{
	if (mount(src, dst, NULL, MS_BIND | rec, NULL) < 0)
		die("cannot mount %s on %s: %s", src, dst, strerror(errno));
}

static int is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int replaced(const char *name)
{
	size_t i;
	if (!strcmp(name, "run"))
		return 1;
	for (i = 0; i < sizeof hostdirs / sizeof *hostdirs; i++)
		if (!strcmp(name, hostdirs[i]))
			return 1;
	return 0;
}

static void enter_root(const struct source *s, const char *r)
{
	int old = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (old < 0 || chdir(r) < 0 ||
	    (syscall(155, ".", ".") < 0 ? chroot(".") < 0
					: fchdir(old) < 0 || mount(NULL, ".", NULL, MS_REC | MS_SLAVE, NULL) < 0 ||
						  umount2(".", MNT_DETACH) < 0 || chdir("/") < 0))
		die("cannot enter the view of %s: %s", s->name, strerror(errno));
	close(old);
}

static void open_view(const struct source *s, int script)
{
	char *r = view_root(s), cwd[4096], *src, *dst;
	int fd = -1, shared = run_shared();
	unsigned i;
	DIR *d;
	struct dirent *e;
	if (!is_dir(r))
		die("%s: nothing is installed from this source", s->name);
	src = fmt("%s/etc", r);
	mkdir(src, 0755);
	free(src);
	if (!getcwd(cwd, sizeof cwd))
		strcpy(cwd, "/");
	if (geteuid()) {
		char *map;
		uid_t uid = getuid();
		gid_t gid = getgid();
		if (unshare(CLONE_NEWUSER | CLONE_NEWNS) < 0)
			die("cannot open a private view: %s", strerror(errno));
		put_file("/proc/self/setgroups", "deny");
		map = fmt("%u %u 1", (unsigned)uid, (unsigned)uid);
		put_file("/proc/self/uid_map", map);
		free(map);
		map = fmt("%u %u 1", (unsigned)gid, (unsigned)gid);
		put_file("/proc/self/gid_map", map);
		free(map);
	} else if (unshare(CLONE_NEWNS) < 0)
		die("cannot open a private view: %s", strerror(errno));
	if (shared)
		private_but_run();
	if ((!shared && mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) < 0) || (fd = open(r, O_RDONLY | O_DIRECTORY | O_CLOEXEC)) < 0 ||
	    mount("tmpfs", r, "tmpfs", 0, "mode=755") < 0)
		die("cannot prepare the view of %s: %s", s->name, strerror(errno));
	src = fmt("/proc/self/fd/%d", fd);
	d = opendir(src);
	free(src);
	while (d && (e = readdir(d))) {
		struct stat st;
		if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))
			continue;
		if (replaced(e->d_name))
			continue;
		src = fmt("/proc/self/fd/%d/%s", fd, e->d_name);
		dst = fmt("%s/%s", r, e->d_name);
		if (lstat(src, &st) == 0) {
			if (S_ISLNK(st.st_mode) && !strcmp(e->d_name, "etc"))
				warn("%s: /etc is a symlink in this source, using an empty /etc", s->name);
			else if (S_ISLNK(st.st_mode)) {
				char t[4096];
				ssize_t n = readlink(src, t, sizeof t - 1);
				if (n > 0) {
					t[n] = 0;
					symlink(t, dst);
				}
			} else if (S_ISDIR(st.st_mode)) {
				mkdir(dst, 0755);
				bind(src, dst, MS_REC);
			}
		}
		free(src);
		free(dst);
	}
	if (d)
		closedir(d);
	{
		static const char *const merged[][2] = { { "bin", "usr/bin" }, { "sbin", "usr/sbin" }, { "lib", "usr/lib" },
							 { "lib64", "usr/lib64" }, { "lib64", "usr/lib" } };
		for (i = 0; i < sizeof merged / sizeof *merged; i++) {
			char *link = fmt("%s/%s", r, merged[i][0]), *target = fmt("%s/%s", r, merged[i][1]);
			struct stat st;
			if (lstat(link, &st) < 0 && is_dir(target))
				symlink(merged[i][1], link);
			free(link);
			free(target);
		}
	}
	for (i = 0; i < sizeof hostdirs / sizeof *hostdirs; i++) {
		char *h = fmt("/%s", hostdirs[i]);
		if (is_dir(h)) {
			dst = fmt("%s/%s", r, hostdirs[i]);
			mkdir(dst, 0755);
			if (mount(h, dst, NULL, MS_BIND | MS_REC, NULL) < 0 && strcmp(hostdirs[i], "root"))
				die("cannot mount %s on %s: %s", h, dst, strerror(errno));
			free(dst);
		}
		free(h);
	}
	dst = fmt("%s/run", r);
	mkdir(dst, 0755);
	if (shared ? mount("/run", dst, NULL, MS_BIND | MS_REC, NULL) < 0 : mount("tmpfs", dst, "tmpfs", 0, "mode=755") < 0)
		die("cannot mount %s: %s", dst, strerror(errno));
	free(dst);
	{
		char *etc = fmt("%s/etc", r);
		mkdir(etc, 0755);
		for (i = 0; i < sizeof hostetc / sizeof *hostetc; i++) {
			char *hr = fmt("/etc/%s", hostetc[i]), *to = fmt("%s/%s", etc, hostetc[i]);
			struct stat st;
			int tfd;
			if (i < 2 && merge_ids(hr, to) == 0) {
				free(hr);
				free(to);
				continue;
			}
			if (access(hr, R_OK) == 0 && lstat(to, &st) < 0 &&
			    (tfd = open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644)) >= 0)
				close(tfd);
			if (access(hr, R_OK) == 0 && stat(to, &st) == 0 && S_ISREG(st.st_mode) &&
			    mount(hr, to, NULL, MS_BIND, NULL) == 0)
				mount(NULL, to, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL);
			free(hr);
			free(to);
		}
		if (!geteuid() && !script)
			merge_shadow(r, etc);
		free(etc);
	}
	dst = fmt("%s/run/host", r);
	mkdir(dst, 0755);
	mount("/", dst, NULL, MS_BIND | MS_REC, NULL);
	free(dst);
	enter_root(s, r);
	if (chdir(cwd) < 0 && chdir("/") < 0)
		die("cannot enter /: %s", strerror(errno));
	close(fd);
	free(r);
	setenv("APPIMAGE_EXTRACT_AND_RUN", "1", 0);
	setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
}

void enter_view(const struct source *s)
{
	open_view(s, 0);
}

static int start(const struct source *s, char **argv)
{
	execvp(argv[0], argv);
	warn("%s: %s (in %s)", argv[0], strerror(errno), s->name);
	_exit(errno == ENOENT ? 127 : 126);
}

int run_in(const struct source *s, char **argv)
{
	enter_view(s);
	return start(s, argv);
}

int run_script(const struct source *s, char **argv)
{
	open_view(s, 1);
	if (chdir("/") < 0)
		die("cannot enter /: %s", strerror(errno));
	setenv("LC_ALL", "C.UTF-8", 1);
	return start(s, argv);
}

int cmd_run(int argc, char **argv)
{
	struct source *s;
	static char *shell[] = { "sh", NULL };
	if (!argc)
		die("run: which source?");
	load_sources();
	if (!(s = find_source(argv[0])))
		die("%s: no such source", argv[0]);
	return run_in(s, argc > 1 ? argv + 1 : shell);
}

static int provides_cmd(const struct source *s, const char *name)
{
	char *r = view_root(s);
	unsigned i;
	int found = 0;
	for (i = 0; i < sizeof bindirs / sizeof *bindirs && !found; i++) {
		char *p = fmt("%s/%s/%s", r, bindirs[i], name);
		struct stat st;
		found = lstat(p, &st) == 0 && !S_ISDIR(st.st_mode);
		free(p);
	}
	free(r);
	return found;
}

int shim_main(const char *name, char **argv)
{
	const char *pin;
	int i;
	argv[0] = (char *)name;
	load_sources();
	pin = pinned(name);
	if (pin && strcmp(pin, "bishop"))
		return run_in(find_source(pin), argv);
	for (i = 0; i < nsources; i++)
		if (provides_cmd(&sources[i], name))
			return run_in(&sources[i], argv);
	die("%s: no source provides this command any more", name);
	return 127;
}

static int ours(const char *link)
{
	char t[4096];
	ssize_t n = readlink(link, t, sizeof t - 1);
	struct stat st;
	if (n < 0)
		return lstat(link, &st) < 0;
	t[n] = 0;
	return !strncmp(t, "/var/lib/bpk/roots/", 19);
}

static void set_link(const char *rel, const char *target)
{
	char *link = fmt("%s/%s", root, rel), *dir = xstrdup(link);
	*strrchr(dir, '/') = 0;
	if (ours(link)) {
		unlink(link);
		if (target) {
			mkdir_p(dir, 0755);
			symlink(target, link);
		}
	}
	free(dir);
	free(link);
}

static const struct source *provider(const char *what, const char *type, const char *probe)
{
	const char *pin = pinned(what);
	int i;
	for (i = 0; i < nsources; i++) {
		char *p = fmt("%s/var/lib/bpk/roots/%s/%s", root, sources[i].name, probe);
		int ok = (pin ? !strcmp(pin, sources[i].name) : !strcmp(sources[i].type, type)) && access(p, F_OK) == 0;
		free(p);
		if (ok)
			return &sources[i];
	}
	return NULL;
}

static void refresh_links(void)
{
	const struct source *g = provider("glibc", "deb", "usr/lib/x86_64-linux-gnu/libc.so.6");
	const struct source *m = provider("musl", "apk", "lib/ld-musl-x86_64.so.1");
	char *t = g ? fmt("/var/lib/bpk/roots/%s/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2", g->name) : NULL;
	char *libs = g ? fmt("/var/lib/bpk/roots/%s/usr/lib/x86_64-linux-gnu", g->name) : NULL;
	set_link("lib64/ld-linux-x86-64.so.2", t);
	set_link("usr/lib/x86_64-linux-gnu", libs);
	set_link("lib/x86_64-linux-gnu", libs);
	free(t);
	free(libs);
	t = m ? fmt("/var/lib/bpk/roots/%s/lib/ld-musl-x86_64.so.1", m->name) : NULL;
	set_link("lib/ld-musl-x86_64.so.1", t);
	free(t);
	{
		char *path = fmt("%s/etc/ld-musl-x86_64.path", root), *old = read_file(path);
		if (!old || !strncmp(old, "/var/lib/bpk/roots/", 19)) {
			if (m) {
				char *text = fmt("/var/lib/bpk/roots/%s/lib\n/var/lib/bpk/roots/%s/usr/lib\n"
						 "/var/lib/bpk/roots/%s/usr/local/lib\n", m->name, m->name, m->name);
				write_atomic(path, text, strlen(text));
				free(text);
			} else if (old)
				unlink(path);
		}
		free(old);
		free(path);
	}
}

void refresh_shims(void)
{
	refresh_links();
	char *dir = fmt("%s/var/lib/bpk/bin", root);
	DIR *d;
	struct dirent *e;
	int i;
	unsigned k;
	mkdir_p(dir, 0755);
	if ((d = opendir(dir))) {
		while ((e = readdir(d))) {
			char *p = fmt("%s/%s", dir, e->d_name), t[64];
			ssize_t n = readlink(p, t, sizeof t - 1);
			if (n > 0 && (t[n] = 0, !strcmp(t, "/bin/bpk")))
				unlink(p);
			free(p);
		}
		closedir(d);
	}
	for (i = 0; i < nsources; i++) {
		char *r = view_root(&sources[i]);
		for (k = 0; k < sizeof bindirs / sizeof *bindirs; k++) {
			char *bd = fmt("%s/%s", r, bindirs[k]);
			struct stat st;
			if (lstat(bd, &st) < 0 || !S_ISDIR(st.st_mode) || !(d = opendir(bd))) {
				free(bd);
				continue;
			}
			while ((e = readdir(d))) {
				char *p;
				if (e->d_name[0] == '.' || !strcmp(e->d_name, "bpk"))
					continue;
				p = fmt("%s/%s", dir, e->d_name);
				symlink("/bin/bpk", p);
				free(p);
			}
			closedir(d);
			free(bd);
		}
		free(r);
	}
	free(dir);
}
