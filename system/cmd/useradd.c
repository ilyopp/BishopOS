#include <account.h>
#include <dirent.h>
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

static const char *prog;

static void die(const char *fmt, const char *arg)
{
	fprintf(stderr, "%s: ", prog);
	fprintf(stderr, fmt, arg);
	fputc('\n', stderr);
	exit(1);
}

static void put(const char *path, const char *name, const char *line)
{
	if (account_put(path, name, line) < 0)
		die("cannot update %s", path);
}

static int split(char *line, char **f, int n)
{
	int i = 0;
	line[strcspn(line, "\n")] = 0;
	f[i++] = line;
	while (i < n && (line = strchr(line, ':'))) {
		*line++ = 0;
		f[i++] = line;
	}
	return i;
}

static int read_entry(const char *path, const char *name, char *line, size_t size, char **f, int n)
{
	FILE *fp = fopen(path, "r");
	size_t l = strlen(name);
	while (fp && fgets(line, size, fp))
		if (!strncmp(line, name, l) && line[l] == ':' && split(line, f, n) == n) {
			fclose(fp);
			return 0;
		}
	if (fp)
		fclose(fp);
	return -1;
}

static int id_used(const char *path, unsigned id)
{
	FILE *fp = fopen(path, "r");
	char line[1024], *f[4];
	int used = 0;
	while (fp && !used && fgets(line, sizeof line, fp))
		used = split(line, f, 4) >= 3 && strtoul(f[2], NULL, 10) == id;
	if (fp)
		fclose(fp);
	return used;
}

static unsigned top_id(const char *path, unsigned low)
{
	FILE *fp = fopen(path, "r");
	char line[1024], *f[4];
	unsigned top = low, id;
	while (fp && fgets(line, sizeof line, fp))
		if (split(line, f, 4) >= 3 && (id = strtoul(f[2], NULL, 10)) >= top && id < 60000)
			top = id + 1;
	if (fp)
		fclose(fp);
	return top;
}

static unsigned free_id(unsigned want)
{
	unsigned id, g = top_id("/etc/group", want);
	want = top_id("/etc/passwd", want);
	for (id = want > g ? want : g; id < 60000; id++)
		if (!id_used("/etc/passwd", id) && !id_used("/etc/group", id))
			return id;
	for (id = 1000; id < 60000; id++)
		if (!id_used("/etc/passwd", id) && !id_used("/etc/group", id))
			return id;
	die("no free id left%s", "");
	return 0;
}

static unsigned number(const char *s)
{
	char *e;
	unsigned long v = strtoul(s, &e, 10);
	if (!*s || *e || v >= 65534)
		die("%s: not a valid id", s);
	return v;
}

static void members(const char *group, const char *user, int add)
{
	static char line[65536];
	char *f[4], *m, *next, *out;
	size_t ul = strlen(user), len, size;
	int have = 0;
	if (read_entry("/etc/group", group, line, sizeof line, f, 4) < 0)
		die("no group %s", group);
	size = sizeof line + ul + 2;
	if (!(out = malloc(size)))
		die("out of memory%s", "");
	len = snprintf(out, size, "%s:%s:%s:", f[0], f[1], f[2]);
	for (m = f[3]; *m; m = next) {
		size_t l = strcspn(m, ",");
		next = m + l + !!m[l];
		if (l == ul && !strncmp(m, user, l)) {
			if (!add || have)
				continue;
			have = 1;
		}
		if (l)
			len += snprintf(out + len, size - len, "%s%.*s", out[len - 1] == ':' ? "" : ",", (int)l, m);
	}
	if (add && !have)
		snprintf(out + len, size - len, "%s%s", out[len - 1] == ':' ? "" : ",", user);
	put("/etc/group", group, out);
	free(out);
}

static void each_group(const char *user, const char *keep, int add)
{
	FILE *fp = fopen("/etc/group", "r");
	static char line[65536];
	char **names = NULL, *f[4];
	int n = 0, i;
	while (fp && fgets(line, sizeof line, fp))
		if (split(line, f, 4) == 4 && (names = realloc(names, (n + 1) * sizeof *names)))
			names[n++] = strdup(f[0]);
	if (fp)
		fclose(fp);
	for (i = 0; i < n; i++) {
		int listed = 0;
		const char *k = keep;
		while (k && *k) {
			size_t l = strcspn(k, ",");
			listed |= l == strlen(names[i]) && !strncmp(k, names[i], l);
			k += l + !!k[l];
		}
		if (listed && add)
			members(names[i], user, 1);
		else if (!listed && !add)
			members(names[i], user, 0);
		free(names[i]);
	}
	free(names);
}

static void check_groups(const char *list)
{
	char name[64];
	while (*list) {
		size_t l = strcspn(list, ",");
		snprintf(name, sizeof name, "%.*s", (int)l, list);
		if (!getgrnam(name))
			die("no group %s", name);
		list += l + !!list[l];
	}
}

static void check_field(const char *s)
{
	if (strpbrk(s, ":\n"))
		die("%s: ':' and newlines are not allowed", s);
	if (strlen(s) > 200)
		die("%s: longer than 200 characters", s);
}

static void uses(const char *who, unsigned uid)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char path[64];
		struct stat st;
		if (e->d_name[0] < '0' || e->d_name[0] > '9')
			continue;
		snprintf(path, sizeof path, "/proc/%s", e->d_name);
		if (stat(path, &st) == 0 && st.st_uid == uid)
			die("%s still has programs running, stop them first", who);
	}
	if (d)
		closedir(d);
}

static void remove_at(int dir, const char *name, dev_t dev)
{
	struct stat st, here;
	char **names = NULL;
	int fd, sub, n = 0, i;
	DIR *d;
	struct dirent *e;
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) < 0)
		return;
	if (!S_ISDIR(st.st_mode)) {
		unlinkat(dir, name, 0);
		return;
	}
	if (st.st_dev != dev)
		return;
	fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return;
	if (fstat(fd, &here) < 0 || here.st_dev != dev || here.st_ino != st.st_ino || (sub = dup(fd)) < 0 ||
	    !(d = fdopendir(sub))) {
		close(fd);
		return;
	}
	while ((e = readdir(d)))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && (names = realloc(names, (n + 1) * sizeof *names)))
			names[n++] = strdup(e->d_name);
	closedir(d);
	for (i = 0; i < n; i++) {
		if (names[i])
			remove_at(fd, names[i], dev);
		free(names[i]);
	}
	free(names);
	close(fd);
	unlinkat(dir, name, AT_REMOVEDIR);
}

static void make_home(const char *home, unsigned uid, unsigned gid)
{
	DIR *d;
	struct dirent *e;
	if (mkdir(home, 0700) < 0) {
		if (errno == EEXIST)
			die("%s already exists, not touched", home);
		die("cannot create %s", home);
	}
	if (chown(home, uid, gid) < 0)
		die("cannot give %s to its owner", home);
	if (!(d = opendir("/etc/skel")))
		return;
	while ((e = readdir(d))) {
		char src[4096], dst[4096], buf[8192];
		struct stat st;
		int in, out;
		ssize_t r;
		snprintf(src, sizeof src, "/etc/skel/%s", e->d_name);
		snprintf(dst, sizeof dst, "%s/%s", home, e->d_name);
		if (lstat(src, &st) < 0 || !S_ISREG(st.st_mode))
			continue;
		if ((in = open(src, O_RDONLY | O_CLOEXEC)) < 0)
			continue;
		out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, st.st_mode & 0777);
		while (out >= 0 && (r = read(in, buf, sizeof buf)) > 0)
			if (write(out, buf, r) != r)
				break;
		if (out >= 0) {
			fchown(out, uid, gid);
			close(out);
		}
		close(in);
	}
	closedir(d);
}

static int useradd(int argc, char **argv)
{
	const char *home = NULL, *shell = "/bin/bsh", *groups = NULL, *comment = "", *name;
	char homebuf[128], line[1024], *f[4];
	struct stat st;
	unsigned uid = 0, gid;
	int i, mk = 0, fixed = 0;
	for (i = 1; i < argc - 1; i++)
		if (!strcmp(argv[i], "-m"))
			mk = 1;
		else if (!strcmp(argv[i], "-d"))
			home = argv[++i];
		else if (!strcmp(argv[i], "-s"))
			shell = argv[++i];
		else if (!strcmp(argv[i], "-G"))
			groups = argv[++i];
		else if (!strcmp(argv[i], "-c"))
			comment = argv[++i];
		else if (!strcmp(argv[i], "-u"))
			uid = number(argv[++i]), fixed = 1;
		else
			break;
	if (i != argc - 1)
		die("usage: useradd [-m] [-d home] [-s shell] [-G groups] [-c comment] [-u uid] name%s", "");
	name = argv[i];
	if (!account_name_ok(name))
		die("%s: names are lowercase letters, digits, '_' and '-'", name);
	if (getpwnam(name))
		die("user %s already exists", name);
	check_field(comment);
	check_field(shell);
	if (home)
		check_field(home);
	if (groups)
		check_groups(groups);
	if (!home) {
		snprintf(homebuf, sizeof homebuf, "/home/%s", name);
		home = homebuf;
	}
	if (mk && lstat(home, &st) == 0)
		die("%s already exists, not touched", home);
	if (fixed && id_used("/etc/passwd", uid))
		die("uid %s is taken", "asked");
	if (!fixed)
		uid = free_id(1000);
	if (read_entry("/etc/group", name, line, sizeof line, f, 4) == 0)
		gid = strtoul(f[2], NULL, 10);
	else {
		gid = id_used("/etc/group", uid) ? free_id(1000) : uid;
		snprintf(line, sizeof line, "%s:x:%u:", name, gid);
		put("/etc/group", name, line);
	}
	snprintf(line, sizeof line, "%s:!:%ld:0:99999:7:::", name, (long)(time(NULL) / 86400));
	put("/etc/shadow", name, line);
	snprintf(line, sizeof line, "%s:x:%u:%u:%s:%s:%s", name, uid, gid, comment, home, shell);
	put("/etc/passwd", name, line);
	if (groups)
		each_group(name, groups, 1);
	if (mk) {
		mkdir("/home", 0755);
		make_home(home, uid, gid);
	}
	return 0;
}

static int userdel(int argc, char **argv)
{
	char line[1024], gline[1024], *f[7], *g[4];
	int rm = argc == 3 && !strcmp(argv[1], "-r");
	const char *name = argv[argc - 1];
	struct stat st;
	if (argc != 2 + rm)
		die("usage: userdel [-r] name%s", "");
	if (read_entry("/etc/passwd", name, line, sizeof line, f, 7) < 0)
		die("no user %s", name);
	if (!strtoul(f[2], NULL, 10))
		die("%s has uid 0, refused", name);
	uses(name, strtoul(f[2], NULL, 10));
	each_group(name, NULL, 0);
	put("/etc/shadow", name, NULL);
	put("/etc/passwd", name, NULL);
	if (read_entry("/etc/group", name, gline, sizeof gline, g, 4) == 0 && !strcmp(g[2], f[3]) && !*g[3])
		put("/etc/group", name, NULL);
	if (rm && f[5][0] == '/' && f[5][1] && lstat(f[5], &st) == 0 && S_ISDIR(st.st_mode) &&
	    st.st_uid == strtoul(f[2], NULL, 10))
		remove_at(AT_FDCWD, f[5], st.st_dev);
	else if (rm && lstat(f[5], &st) == 0)
		fprintf(stderr, "userdel: %s is not a home owned by %s, kept\n", f[5], name);
	return 0;
}

static int usermod(int argc, char **argv)
{
	char line[1024], out[1024], sline[1024], *f[7], *s[9];
	const char *groups = NULL, *name = argv[argc - 1];
	int i, append = 0, lock = 0, unlock = 0;
	if (argc < 3 || read_entry("/etc/passwd", name, line, sizeof line, f, 7) < 0)
		die("usage: usermod [-a] [-G groups] [-s shell] [-d home] [-c comment] [-L] [-U] name%s", "");
	for (i = 1; i < argc - 1; i++)
		if (!strcmp(argv[i], "-a"))
			append = 1;
		else if (!strcmp(argv[i], "-L"))
			lock = 1;
		else if (!strcmp(argv[i], "-U"))
			unlock = 1;
		else if (i + 1 < argc - 1 && !strcmp(argv[i], "-G"))
			check_groups(groups = argv[++i]);
		else if (i + 1 < argc - 1 && (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-d") || !strcmp(argv[i], "-c"))) {
			check_field(argv[i + 1]);
			f[argv[i][1] == 's' ? 6 : argv[i][1] == 'd' ? 5 : 4] = argv[i + 1];
			i++;
		} else
			die("%s: unknown option", argv[i]);
	snprintf(out, sizeof out, "%s:%s:%s:%s:%s:%s:%s", f[0], f[1], f[2], f[3], f[4], f[5], f[6]);
	put("/etc/passwd", name, out);
	if (groups) {
		if (!append)
			each_group(name, groups, 0);
		each_group(name, groups, 1);
	}
	if ((lock || unlock) && read_entry("/etc/shadow", name, sline, sizeof sline, s, 9) == 0) {
		const char *h = s[1];
		while (*h == '!')
			h++;
		if (unlock && !*h)
			die("%s has no password to unlock, set one with passwd", name);
		snprintf(out, sizeof out, "%s:%s%s:%s:%s:%s:%s:%s:%s:%s", s[0], lock ? "!" : "", h, s[2], s[3], s[4], s[5],
			 s[6], s[7], s[8]);
		put("/etc/shadow", name, out);
	}
	return 0;
}

static int groupadd(int argc, char **argv)
{
	char line[256];
	unsigned gid;
	const char *name = argv[argc - 1];
	if (!(argc == 2 || (argc == 4 && !strcmp(argv[1], "-g"))))
		die("usage: groupadd [-g gid] name%s", "");
	if (!account_name_ok(name))
		die("%s: names are lowercase letters, digits, '_' and '-'", name);
	if (getgrnam(name))
		die("group %s already exists", name);
	if (argc == 4) {
		gid = number(argv[2]);
		if (id_used("/etc/group", gid))
			die("gid %s is taken", argv[2]);
	} else
		gid = free_id(1000);
	snprintf(line, sizeof line, "%s:x:%u:", name, gid);
	put("/etc/group", name, line);
	return 0;
}

static int groupdel(int argc, char **argv)
{
	struct group *g;
	FILE *fp;
	char line[1024], *f[7];
	gid_t gid;
	if (argc != 2)
		die("usage: groupdel name%s", "");
	if (!(g = getgrnam(argv[1])))
		die("no group %s", argv[1]);
	gid = g->gr_gid;
	if (!gid)
		die("%s has gid 0, refused", argv[1]);
	fp = fopen("/etc/passwd", "r");
	while (fp && fgets(line, sizeof line, fp))
		if (split(line, f, 7) == 7 && strtoul(f[3], NULL, 10) == gid)
			die("%s is the main group of a user, refused", argv[1]);
	if (fp)
		fclose(fp);
	put("/etc/group", argv[1], NULL);
	return 0;
}

int main(int argc, char **argv)
{
	int lock, r;
	prog = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	if (getuid() != 0)
		die("only root can change accounts%s", "");
	umask(022);
	if ((lock = account_lock()) < 0)
		die("cannot lock the account files%s", "");
	r = !strcmp(prog, "userdel")    ? userdel(argc, argv)
	    : !strcmp(prog, "usermod")  ? usermod(argc, argv)
	    : !strcmp(prog, "groupadd") ? groupadd(argc, argv)
	    : !strcmp(prog, "groupdel") ? groupdel(argc, argv)
					: useradd(argc, argv);
	close(lock);
	return r;
}
