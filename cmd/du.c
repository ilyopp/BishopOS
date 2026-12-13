#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int summary, human, every, total, onefs, apparent, depth = -1, status;
static unsigned long long unit = 1024;
static struct {
	dev_t dev;
	ino_t ino;
} *seen;
static size_t nseen, capseen;

static void show(unsigned long long b, const char *path)
{
	static const char units[] = "KMGTPE";
	if (human) {
		double v = b / 1024.0;
		int u = 0;
		while (v >= 1024 && units[u + 1]) {
			v /= 1024;
			u++;
		}
		if (v < 10 && v > 0)
			printf("%.1f%c\t%s\n", v, units[u], path);
		else
			printf("%.0f%c\t%s\n", v, units[u], path);
	} else
		printf("%llu\t%s\n", (b + unit - 1) / unit, path);
}

static int again(const struct stat *st)
{
	size_t i;
	if (st->st_nlink < 2 || S_ISDIR(st->st_mode))
		return 0;
	for (i = 0; i < nseen; i++)
		if (seen[i].dev == st->st_dev && seen[i].ino == st->st_ino)
			return 1;
	if (nseen == capseen) {
		capseen = capseen ? capseen * 2 : 256;
		if (!(seen = realloc(seen, capseen * sizeof *seen))) {
			perror("du");
			exit(1);
		}
	}
	seen[nseen].dev = st->st_dev;
	seen[nseen++].ino = st->st_ino;
	return 0;
}

static unsigned long long walk(const char *path, dev_t root, int level)
{
	struct stat st;
	unsigned long long sum;
	DIR *d;
	struct dirent *e;
	if (lstat(path, &st) < 0) {
		fprintf(stderr, "du: %s: %s\n", path, strerror(errno));
		status = 1;
		return 0;
	}
	if (again(&st))
		return 0;
	sum = apparent ? (unsigned long long)st.st_size : (unsigned long long)st.st_blocks * 512;
	if (S_ISDIR(st.st_mode) && (!onefs || st.st_dev == root)) {
		if (!(d = opendir(path))) {
			fprintf(stderr, "du: %s: %s\n", path, strerror(errno));
			status = 1;
		} else {
			while ((e = readdir(d))) {
				char *sub;
				size_t l;
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				l = strlen(path) + strlen(e->d_name) + 2;
				if (!(sub = malloc(l))) {
					perror("du");
					exit(1);
				}
				snprintf(sub, l, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e->d_name);
				sum += walk(sub, root, level + 1);
				free(sub);
			}
			closedir(d);
		}
	}
	if (!summary && (S_ISDIR(st.st_mode) || every || !level) && (depth < 0 || level <= depth))
		show(sum, path);
	else if (summary && !level)
		show(sum, path);
	return sum;
}

int main(int argc, char **argv)
{
	unsigned long long grand = 0;
	struct stat st;
	int c;
	while ((c = getopt(argc, argv, "shacxkmbd:")) != -1)
		switch (c) {
		case 's': summary = 1; break;
		case 'h': human = 1; break;
		case 'a': every = 1; break;
		case 'c': total = 1; break;
		case 'x': onefs = 1; break;
		case 'k': unit = 1024; break;
		case 'm': unit = 1 << 20; break;
		case 'b': apparent = 1; unit = 1; break;
		case 'd': depth = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: du [-s] [-h] [-a] [-c] [-x] [-k|-m|-b] [-d DEPTH] [FILE...]\n");
			return 2;
		}
	if (optind == argc)
		argv[--optind] = ".";
	for (; optind < argc; optind++)
		grand += walk(argv[optind], lstat(argv[optind], &st) == 0 ? st.st_dev : 0, 0);
	if (total)
		show(grand, "total");
	return status;
}
