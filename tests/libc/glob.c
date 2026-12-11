#include <stdio.h>
#include <glob.h>
#include <fnmatch.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
int main(void)
{
	const char *t[][2] = { {"*.c","a.c"}, {"*.c",".a.c"}, {"a*b*c","axxbyyc"}, {"a*b*c","axxbyy"}, {"[a-c]x","bx"}, {"[!a-c]x","bx"}, {"[]]","]"}, {"[[:digit:]]*","7up"},
		{"*/b","a/b"}, {"\\*","*"}, {"?","/"}, {"a?c","a.c"}, {"*","" }, {"**a","a"}, {"[^x]","y"}, {"x[","x["}, {"*/.b","a/.b"}, {".*", "."}, {0,0} };
	int i, fl[] = { 0, FNM_PATHNAME, FNM_PERIOD, FNM_PATHNAME | FNM_PERIOD, FNM_NOESCAPE };
	glob_t g;
	const char *gp[] = { "*/*.c", "d1/s*.h", "nothere*", "d1/", "[a-c]*", "*", ".*", "d2/../d1/x.c", "missing", "d*/", 0 };
	static const char *mk[] = { "d1/x.c", "d1/s1.h", "d1/s2.h", "d1/.hid.c", "d2/y.c", "a", "b.txt", "c", ".dot", 0 };
	char dir[64];
	for (i = 0; t[i][0]; i++) {
		int k;
		printf("%s %s:", t[i][0], t[i][1]);
		for (k = 0; k < 5; k++)
			printf(" %d", fnmatch(t[i][0], t[i][1], fl[k]));
		printf("\n");
	}
	snprintf(dir, sizeof dir, "/tmp/libc-glob-%d", (int)getpid());
	mkdir(dir, 0700);
	chdir(dir);
	mkdir("d1", 0700);
	mkdir("d2", 0700);
	for (i = 0; mk[i]; i++)
		close(open(mk[i], O_CREAT | O_WRONLY, 0600));
	for (i = 0; gp[i]; i++) {
		size_t k;
		int r = glob(gp[i], GLOB_MARK, 0, &g);
		printf("%s r=%d n=%zu:", gp[i], r, r ? 0 : g.gl_pathc);
		for (k = 0; !r && k < g.gl_pathc && k < 6; k++)
			printf(" %s", g.gl_pathv[k]);
		printf("\n");
		if (!r)
			globfree(&g);
	}
	for (i = 0; mk[i]; i++)
		unlink(mk[i]);
	rmdir("d1");
	rmdir("d2");
	chdir("/");
	printf("cleanup %d\n", rmdir(dir));
	return 0;
}
