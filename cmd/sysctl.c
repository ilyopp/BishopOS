#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int nameonly;

static void path_of(const char *key, char *out, size_t n)
{
	size_t i, l;
	snprintf(out, n, "/proc/sys/%s", key);
	for (i = 10, l = strlen(out); i < l; i++)
		if (out[i] == '.')
			out[i] = '/';
}

static int show(const char *path)
{
	char buf[4096], key[1024];
	FILE *f = fopen(path, "r");
	size_t n, i;
	if (!f)
		return -1;
	n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	while (n && buf[n - 1] == '\n')
		buf[--n] = 0;
	for (i = 0; i < n; i++)
		if (buf[i] == '\n' || buf[i] == '\t')
			buf[i] = ' ';
	snprintf(key, sizeof key, "%s", path + 10);
	for (i = 0; key[i]; i++)
		if (key[i] == '/')
			key[i] = '.';
	if (nameonly)
		puts(buf);
	else
		printf("%s = %s\n", key, buf);
	return 0;
}

static void all(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char p[1024];
		struct stat st;
		if (e->d_name[0] == '.')
			continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (lstat(p, &st) < 0)
			continue;
		if (S_ISDIR(st.st_mode))
			all(p);
		else if (st.st_mode & 0444)
			show(p);
	}
	if (d)
		closedir(d);
}

static int set(const char *key, const char *value)
{
	char p[1024];
	FILE *f;
	path_of(key, p, sizeof p);
	if (!(f = fopen(p, "w")) || fputs(value, f) < 0 || fclose(f)) {
		fprintf(stderr, "sysctl: %s: %s\n", key, strerror(errno));
		return 1;
	}
	return show(p) < 0;
}

static int load(const char *file)
{
	FILE *f = fopen(file, "r");
	char line[1024];
	int status = 0;
	if (!f) {
		fprintf(stderr, "sysctl: %s: %s\n", file, strerror(errno));
		return 1;
	}
	while (fgets(line, sizeof line, f)) {
		char *k = line, *eq, *v, *end;
		while (*k == ' ' || *k == '\t')
			k++;
		if (*k == '#' || *k == ';' || *k == '\n' || !*k || !(eq = strchr(k, '=')))
			continue;
		for (end = eq; end > k && (end[-1] == ' ' || end[-1] == '\t'); end--)
			;
		*end = 0;
		for (v = eq + 1; *v == ' ' || *v == '\t'; v++)
			;
		v[strcspn(v, "\n")] = 0;
		status |= set(k, v);
	}
	fclose(f);
	return status;
}

int main(int argc, char **argv)
{
	int i, status = 0;
	if (argc < 2)
		goto usage;
	for (i = 1; i < argc; i++) {
		char p[1024], *eq;
		if (!strcmp(argv[i], "-a")) {
			all("/proc/sys");
			continue;
		}
		if (!strcmp(argv[i], "-n")) {
			nameonly = 1;
			continue;
		}
		if (!strcmp(argv[i], "-w"))
			continue;
		if (!strcmp(argv[i], "-p")) {
			status |= load(i + 1 < argc ? argv[++i] : "/etc/sysctl.conf");
			continue;
		}
		if (argv[i][0] == '-')
			goto usage;
		if ((eq = strchr(argv[i], '='))) {
			*eq = 0;
			status |= set(argv[i], eq + 1);
			continue;
		}
		path_of(argv[i], p, sizeof p);
		if (show(p) < 0) {
			fprintf(stderr, "sysctl: %s: %s\n", argv[i], strerror(errno));
			status = 1;
		}
	}
	return status;
usage:
	fprintf(stderr, "usage: sysctl [-n] [-a] [-p [FILE]] [KEY[=VALUE]...]\n");
	return 1;
}
