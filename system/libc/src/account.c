#include <account.h>
#include <crypt.h>
#include <grp.h>
#include <pwd.h>
#include <errno.h>
#include <fcntl.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

int account_lock(void)
{
	int fd = open("/etc/.pwd.lock", O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0 || flock(fd, LOCK_EX) < 0)
		return -1;
	return fd;
}

int account_put(const char *path, const char *name, const char *line)
{
	char tmp[256], *buf = NULL;
	size_t cap = 0;
	ssize_t got;
	FILE *in, *out;
	struct stat st;
	size_t l = strlen(name);
	int fd, done = 0, bad = 0;
	if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp)
		return -1;
	in = fopen(path, "r");
	if (in && fstat(fileno(in), &st) < 0)
		bad = 1;
	if (!in) {
		st.st_mode = !strcmp(path, "/etc/shadow") ? 0600 : 0644;
		st.st_uid = geteuid();
		st.st_gid = getegid();
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0 || !(out = fdopen(fd, "w"))) {
		if (in)
			fclose(in);
		if (fd >= 0)
			close(fd);
		return -1;
	}
	while (in && (got = getline(&buf, &cap, in)) > 0) {
		if (!strncmp(buf, name, l) && buf[l] == ':') {
			if (line && !done)
				fprintf(out, "%s\n", line);
			done = 1;
			continue;
		}
		fwrite(buf, 1, got, out);
		if (buf[got - 1] != '\n')
			fputc('\n', out);
	}
	free(buf);
	if (in && ferror(in))
		bad = 1;
	if (line && !done)
		fprintf(out, "%s\n", line);
	if (in)
		fclose(in);
	if (fflush(out) || fchown(fd, st.st_uid, st.st_gid) || fchmod(fd, st.st_mode & 07777) || fsync(fd))
		bad = 1;
	if (fclose(out))
		bad = 1;
	if (bad || rename(tmp, path) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int account_ask(const char *prompt, char *buf, size_t n)
{
	struct termios old, raw;
	int fd = open("/dev/tty", O_RDWR | O_CLOEXEC), own = fd >= 0, quiet;
	size_t len = 0;
	char c;
	ssize_t r;
	if (!own)
		fd = 0;
	quiet = tcgetattr(fd, &old) == 0;
	if (quiet) {
		raw = old;
		raw.c_lflag &= ~(ECHO | ECHONL | ISIG);
		raw.c_lflag |= ICANON;
		tcsetattr(fd, TCSAFLUSH, &raw);
	}
	dprintf(own ? fd : 2, "%s", prompt);
	while ((r = read(fd, &c, 1)) == 1 && c != '\n' && c != 3 && c != 4)
		if (len + 1 < n)
			buf[len++] = c;
	if (r == 1 && (c == 3 || c == 4)) {
		r = -1;
		len = 0;
	}
	buf[len] = 0;
	if (quiet) {
		tcsetattr(fd, TCSAFLUSH, &old);
		dprintf(own ? fd : 2, "\n");
	}
	if (own)
		close(fd);
	return r < 0 || (r == 0 && !len) ? -1 : 0;
}

static int same(const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b), i;
	unsigned char d = la != lb;
	for (i = 0; i < la && i < lb; i++)
		d |= a[i] ^ b[i];
	return !d;
}

int account_open(const char *user)
{
	struct spwd *sp = getspnam(user);
	return sp && !*sp->sp_pwdp;
}

int account_check(const char *user, const char *pass)
{
	struct spwd *sp = getspnam(user);
	char hash[256], *h;
	if (!sp || strncmp(sp->sp_pwdp, "$6$", 3) || strlen(sp->sp_pwdp) >= sizeof hash) {
		crypt(pass, "$6$bishopbishopbi");
		return 0;
	}
	strcpy(hash, sp->sp_pwdp);
	h = crypt(pass, hash);
	return h && same(h, hash);
}

char *account_hash(const char *pass)
{
	static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	unsigned char r[16];
	char setting[32];
	int i;
	if (getrandom(r, sizeof r, 0) != (ssize_t)sizeof r)
		return NULL;
	strcpy(setting, "$6$");
	for (i = 0; i < 16; i++)
		setting[3 + i] = b64[r[i] & 63];
	setting[19] = 0;
	return crypt(pass, setting);
}

int account_name_ok(const char *name)
{
	size_t i;
	if (!*name || strlen(name) > 32 || !((*name >= 'a' && *name <= 'z') || *name == '_'))
		return 0;
	for (i = 1; name[i]; i++)
		if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_' ||
		      name[i] == '-'))
			return 0;
	return 1;
}

int account_become(const struct passwd *pw)
{
	if (initgroups(pw->pw_name, pw->pw_gid) < 0 || setgid(pw->pw_gid) < 0 || setuid(pw->pw_uid) < 0)
		return -1;
	if (pw->pw_uid && (setuid(0) == 0 || getuid() != pw->pw_uid || geteuid() != pw->pw_uid))
		return -1;
	return 0;
}

void account_sane(void)
{
	int fd;
	while ((fd = open("/dev/null", O_RDWR)) >= 0 && fd < 3)
		;
	if (fd > 2)
		close(fd);
	umask(022);
}
