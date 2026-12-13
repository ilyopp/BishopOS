#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *bindirs[] = { "/bin", "/sbin", "/usr/bin", "/usr/sbin", "/usr/local/bin", "/usr/local/sbin", "/usr/lib", NULL };
static const char *mandirs[] = { "/usr/share/man", "/usr/local/share/man", "/usr/man", NULL };

static int seen(char **list, int n, const char *path)
{
	char real[4096];
	int i;
	if (!realpath(path, real))
		snprintf(real, sizeof real, "%s", path);
	for (i = 0; i < n; i++)
		if (!strcmp(list[i], real))
			return 1;
	list[n] = strdup(real);
	return 0;
}

static void man(const char *dir, const char *name)
{
	DIR *d = opendir(dir), *s;
	struct dirent *e, *f;
	size_t n = strlen(name);
	if (!d)
		return;
	while ((e = readdir(d))) {
		char sub[4096];
		if (strncmp(e->d_name, "man", 3))
			continue;
		snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name);
		if (!(s = opendir(sub)))
			continue;
		while ((f = readdir(s)))
			if (!strncmp(f->d_name, name, n) && f->d_name[n] == '.')
				printf(" %s/%s", sub, f->d_name);
		closedir(s);
	}
	closedir(d);
}

int main(int argc, char **argv)
{
	int i = 1, bin = 1, mp = 1;
	if (i < argc && (!strcmp(argv[i], "-b") || !strcmp(argv[i], "-m"))) {
		bin = argv[i][1] == 'b';
		mp = !bin;
		i++;
	}
	if (i >= argc) {
		fprintf(stderr, "usage: whereis [-b|-m] NAME...\n");
		return 1;
	}
	for (; i < argc; i++) {
		const char *name = strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i];
		char *list[256], path[4096], *pathenv = getenv("PATH") ? strdup(getenv("PATH")) : NULL, *dir, *save;
		int n = 0, k;
		struct stat st;
		printf("%s:", name);
		if (bin) {
			for (k = 0; bindirs[k] && n < 200; k++) {
				snprintf(path, sizeof path, "%s/%s", bindirs[k], name);
				if (!stat(path, &st) && !S_ISDIR(st.st_mode) && !seen(list, n, path)) {
					printf(" %s", path);
					n++;
				}
			}
			for (dir = pathenv ? strtok_r(pathenv, ":", &save) : NULL; dir && n < 250; dir = strtok_r(NULL, ":", &save)) {
				snprintf(path, sizeof path, "%s/%s", dir, name);
				if (!stat(path, &st) && !S_ISDIR(st.st_mode) && !seen(list, n, path)) {
					printf(" %s", path);
					n++;
				}
			}
		}
		if (mp)
			for (k = 0; mandirs[k]; k++)
				man(mandirs[k], name);
		putchar('\n');
		while (n)
			free(list[--n]);
		free(pathenv);
	}
	return 0;
}
