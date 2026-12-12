#include <account.h>
#include <crypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void show(const char *path)
{
	char buf[512];
	FILE *f = fopen(path, "r");
	while (f && fgets(buf, sizeof buf, f))
		fputs(buf, stdout);
	if (f)
		fclose(f);
	puts("--");
}

int main(void)
{
	char dir[64], path[96], *h;
	puts(crypt("Hello world!", "$6$saltstring"));
	puts(crypt("Hello world!", "$6$rounds=10000$saltstringsaltstring"));
	puts(crypt("a very much longer text to encrypt.  This one even stretches over morethan one line.",
		   "$6$rounds=1400$anotherlongsaltstring"));
	puts(crypt("x", "$1$md5") ? "md5 accepted" : "md5 refused");
	h = strdup(account_hash("secret"));
	printf("%d %d %d\n", (int)strlen(h), !strncmp(h, "$6$", 3), !strcmp(crypt("secret", h), h));
	printf("%d %d %d %d %d\n", account_name_ok("alice"), account_name_ok("_b-2"), account_name_ok("Bob"),
	       account_name_ok("a:b"), account_name_ok("9x"));
	snprintf(dir, sizeof dir, "/tmp/acct-%d", (int)getpid());
	if (mkdir(dir, 0700) < 0)
		return 1;
	snprintf(path, sizeof path, "%s/passwd", dir);
	account_put(path, "root", "root:x:0:0:root:/root:/bin/sh");
	account_put(path, "alice", "alice:x:1000:1000::/home/alice:/bin/bsh");
	account_put(path, "al", "al:x:1001:1001::/home/al:/bin/bsh");
	show(path);
	account_put(path, "alice", "alice:x:1000:1000::/home/alice:/bin/sh");
	account_put(path, "al", NULL);
	show(path);
	unlink(path);
	rmdir(dir);
	return 0;
}
