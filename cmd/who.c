#include <ctype.h>
#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

struct session {
	char user[33], tty[24];
	time_t since;
	int pid;
};

static int order(const void *a, const void *b)
{
	const struct session *x = a, *y = b;
	return x->since < y->since ? -1 : x->since > y->since ? 1 : x->pid - y->pid;
}

static int read_text(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t n;
	if (!f)
		return -1;
	n = fread(buf, 1, size - 1, f);
	buf[n] = 0;
	fclose(f);
	return n ? 0 : -1;
}

static void name_tty(unsigned dev, char *out, size_t size)
{
	unsigned a = major(dev), b = minor(dev);
	if (a >= 136 && a <= 143)
		snprintf(out, size, "pts/%u", (a - 136) * 256 + b);
	else if (a == 4)
		snprintf(out, size, b < 64 ? "tty%u" : "ttyS%u", b < 64 ? b : b - 64);
	else
		snprintf(out, size, "%u:%u", a, b);
}

int main(int argc, char **argv)
{
	struct session *v = NULL;
	char buf[8192], path[64], mine[24] = "", *p;
	size_t n = 0;
	time_t boot = 0;
	int c, header = 0, names = 0, self = 0;
	struct dirent *e;
	struct stat st;
	DIR *d;
	while ((c = getopt(argc, argv, "Hmq")) != -1)
		switch (c) {
		case 'H': header = 1; break;
		case 'm': self = 1; break;
		case 'q': names = 1; break;
		default: goto usage;
		}
	if (argc - optind == 2)
		self = 1;
	else if (optind < argc)
		goto usage;
	if (self) {
		if (fstat(0, &st) || !isatty(0))
			return 0;
		name_tty(st.st_rdev, mine, sizeof mine);
	}
	{
		FILE *f = fopen("/proc/stat", "r");
		while (f && fgets(buf, sizeof buf, f))
			if (!strncmp(buf, "btime ", 6))
				boot = strtol(buf + 6, NULL, 10);
		if (f)
			fclose(f);
	}
	if (!(d = opendir("/proc"))) {
		perror("who: /proc");
		return 1;
	}
	while ((e = readdir(d))) {
		unsigned long value[20] = { 0 };
		struct passwd *pw;
		char *comm;
		int pid = atoi(e->d_name);
		if (!isdigit((unsigned char)*e->d_name))
			continue;
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		if (read_text(path, buf, sizeof buf) || stat(path, &st) || !(comm = strchr(buf, '(')) ||
		    !(p = strrchr(buf, ')')) || strlen(p) < 4)
			continue;
		*p = 0;
		p += 3;
		for (int i = 0; i < 20 && *p; i++)
			value[i] = strtoul(p + 1, &p, 10);
		if (value[2] != (unsigned long)pid || !value[3] || !strcmp(comm + 1, "login") ||
		    !strcmp(comm + 1, "getty") || !strcmp(comm + 1, "agetty"))
			continue;
		if (!(v = realloc(v, (n + 1) * sizeof *v))) {
			perror("who");
			return 1;
		}
		name_tty(value[3], v[n].tty, sizeof v[n].tty);
		if (self && strcmp(mine, v[n].tty))
			continue;
		if ((pw = getpwuid(st.st_uid)))
			snprintf(v[n].user, sizeof v[n].user, "%s", pw->pw_name);
		else
			snprintf(v[n].user, sizeof v[n].user, "%u", (unsigned)st.st_uid);
		v[n].since = boot + value[18] / 100;
		v[n++].pid = pid;
	}
	closedir(d);
	if (n)
		qsort(v, n, sizeof *v, order);
	if (names) {
		for (size_t i = 0; i < n; i++)
			printf(i ? " %s" : "%s", v[i].user);
		printf("\n# users=%lu\n", (unsigned long)n);
		return 0;
	}
	if (header)
		printf("%-8s %-12s %s\n", "NAME", "LINE", "TIME");
	for (size_t i = 0; i < n; i++) {
		strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", localtime(&v[i].since));
		printf("%-8s %-12s %s\n", v[i].user, v[i].tty, buf);
	}
	return 0;
usage:
	fprintf(stderr, "usage: who [-Hmq] [am i]\n");
	return 1;
}
