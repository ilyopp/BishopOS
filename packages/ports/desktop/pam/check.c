#define _GNU_SOURCE
#include <crypt.h>
#include <errno.h>
#include <pwd.h>
#include <shadow.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	static char word[1024];
	struct rlimit none = { 0, 0 };
	struct passwd *pw;
	struct spwd *sp;
	const char *want, *made;
	size_t len = 0;
	int good;
	setrlimit(RLIMIT_CORE, &none);
	prctl(PR_SET_DUMPABLE, 0);
	mlock(word, sizeof word);
	if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "open")) || geteuid())
		return 2;
	pw = getpwnam(argv[1]);
	if (getuid() && (!pw || pw->pw_uid != getuid()))
		return 2;
	if (argc == 3) {
		sp = pw ? getspnam(argv[1]) : NULL;
		return !(sp && sp->sp_pwdp && !*sp->sp_pwdp);
	}
	while (len < sizeof word) {
		ssize_t n = read(0, word + len, sizeof word - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return 1;
		len += n;
		if (!word[len - 1])
			break;
	}
	if (len == sizeof word && word[len - 1])
		return 1;
	sp = pw ? getspnam(argv[1]) : NULL;
	want = sp ? sp->sp_pwdp : NULL;
	if (want && !*want) {
		good = !*word;
	} else {
		made = crypt(word, want ? want : "$6$bishop$");
		good = want && made && made[0] != '*' && !strcmp(made, want);
	}
	explicit_bzero(word, sizeof word);
	if (!good)
		sleep(2);
	return !good;
}
