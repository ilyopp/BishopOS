#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char **env;
static size_t nenv;

static void unset(const char *name)
{
	size_t i, len = strlen(name);
	for (i = 0; i < nenv;) {
		if (!strncmp(env[i], name, len) && env[i][len] == '=') {
			memmove(env + i, env + i + 1, (nenv - i) * sizeof *env);
			nenv--;
		} else {
			i++;
		}
	}
}

static void set(char *kv)
{
	char name[4096];
	size_t len = strchr(kv, '=') - kv;
	snprintf(name, sizeof name, "%.*s", (int)len, kv);
	unset(name);
	env[nenv++] = kv;
	env[nenv] = NULL;
}

int main(int argc, char **argv)
{
	char **e;
	int i = 1, j, nul = 0;
	size_t n = 0;
	for (e = environ; *e; e++)
		n++;
	env = malloc((n + argc + 1) * sizeof *env);
	if (!env)
		return 125;
	for (e = environ; *e; e++)
		env[nenv++] = *e;
	env[nenv] = NULL;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!argv[i][1]) {
			nenv = 0;
			env[0] = NULL;
			continue;
		}
		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'i') {
				nenv = 0;
				env[0] = NULL;
			} else if (argv[i][j] == '0') {
				nul = 1;
			} else if (argv[i][j] == 'u') {
				const char *name = argv[i][j + 1] ? argv[i] + j + 1 : argv[++i];
				if (!name) {
					dprintf(2, "env: option requires an argument -- 'u'\nTry 'env --help' for more information.\n");
					return 125;
				}
				unset(name);
				break;
			} else {
				dprintf(2, "env: invalid option -- '%c'\nTry 'env --help' for more information.\n", argv[i][j]);
				return 125;
			}
		}
	}
	for (; i < argc && strchr(argv[i], '='); i++)
		set(argv[i]);
	environ = env;
	if (i == argc) {
		for (e = env; *e; e++)
			printf("%s%c", *e, nul ? 0 : '\n');
		return 0;
	}
	execvp(argv[i], argv + i);
	dprintf(2, "env: '%s': %s\n", argv[i], strerror(errno));
	return errno == ENOENT ? 127 : 126;
}
