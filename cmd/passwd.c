#include <account.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char *field(char *line, int k)
{
	while (k-- && (line = strchr(line, ':')))
		line++;
	return line;
}

int main(int argc, char **argv)
{
	struct timespec pause = { 3, 0 };
	char old[256], a[256], b[256], user[64], entry[512], rest[256] = "0:99999:7:::", *h;
	struct passwd *pw;
	uid_t me = getuid();
	int lock;
	account_sane();
	if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
		fprintf(stderr, "usage: passwd [user]\n");
		return 2;
	}
	pw = argc == 2 ? getpwnam(argv[1]) : getpwuid(me);
	if (!pw || !account_name_ok(pw->pw_name)) {
		fprintf(stderr, "passwd: no such user\n");
		return 1;
	}
	snprintf(user, sizeof user, "%s", pw->pw_name);
	if (me && pw->pw_uid != me) {
		fprintf(stderr, "passwd: only root can change the password of %s\n", user);
		return 1;
	}
	if (me && !account_open(user)) {
		int ok;
		if (account_ask("Current password: ", old, sizeof old) < 0)
			return 1;
		ok = account_check(user, old);
		memset(old, 0, sizeof old);
		if (!ok) {
			nanosleep(&pause, NULL);
			fprintf(stderr, "passwd: wrong password\n");
			return 1;
		}
	}
	if (account_ask("New password: ", a, sizeof a) < 0 || account_ask("Repeat it: ", b, sizeof b) < 0)
		return 1;
	if (strcmp(a, b)) {
		fprintf(stderr, "passwd: the two passwords differ, nothing changed\n");
		return 1;
	}
	if (!*a) {
		fprintf(stderr, "passwd: empty password refused, nothing changed\n");
		return 1;
	}
	h = account_hash(a);
	memset(a, 0, sizeof a);
	memset(b, 0, sizeof b);
	if (!h || (lock = account_lock()) < 0) {
		fprintf(stderr, "passwd: cannot update /etc/shadow\n");
		return 1;
	}
	{
		FILE *f = fopen("/etc/shadow", "r");
		char line[512];
		size_t l = strlen(user);
		while (f && fgets(line, sizeof line, f))
			if (!strncmp(line, user, l) && line[l] == ':') {
				char *r = field(line, 3);
				line[strcspn(line, "\n")] = 0;
				if (r)
					snprintf(rest, sizeof rest, "%s", r);
			}
		if (f)
			fclose(f);
	}
	snprintf(entry, sizeof entry, "%s:%s:%ld:%s", user, h, (long)(time(NULL) / 86400), rest);
	if (account_put("/etc/shadow", user, entry) < 0) {
		fprintf(stderr, "passwd: cannot update /etc/shadow\n");
		return 1;
	}
	close(lock);
	printf("password changed for %s\n", user);
	return 0;
}
