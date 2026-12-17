#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int verbose, dry, links, keep, ask, all, last;

static char *replace(const char *s, const char *from, const char *to)
{
	size_t f = strlen(from), t = strlen(to), n = strlen(s), hits = 0;
	const char *base = strrchr(s, '/'), *p, *hit;
	char *out, *q;
	base = base && !strchr(from, '/') ? base + 1 : s;
	if (!(hit = strstr(base, from)))
		return NULL;
	if (!f && last)
		hit = s + n;
	for (p = hit; f && (p = strstr(p, from)); p += last ? 1 : f) {
		hits++;
		if (last)
			hit = p;
	}
	if (!f || !all)
		hits = 1;
	if (!(out = malloc(n + hits * t + 1))) {
		perror("rename");
		exit(1);
	}
	memcpy(out, s, hit - s);
	q = out + (hit - s);
	for (p = hit; hits--;) {
		const char *next = f && hits ? strstr(p + f, from) : NULL;
		memcpy(q, to, t);
		q += t;
		p += f;
		if (next) {
			memcpy(q, p, next - p);
			q += next - p;
			p = next;
		}
	}
	strcpy(q, p);
	return out;
}

static int confirmed(const char *name)
{
	int c, first;
	printf("rename: overwrite '%s'? ", name);
	fflush(stdout);
	first = c = getchar();
	while (c != '\n' && c != EOF)
		c = getchar();
	return first == 'y' || first == 'Y';
}

static int failed(const char *name)
{
	fflush(stdout);
	fprintf(stderr, "rename: %s: %s\n", name, strerror(errno));
	return -1;
}

static int one(const char *name, const char *from, const char *to)
{
	struct stat st, other;
	char *next, target[4096];
	ssize_t n;
	if (lstat(name, &st))
		return failed(name);
	if (links) {
		if (!S_ISLNK(st.st_mode)) {
			errno = EINVAL;
			return failed(name);
		}
		n = readlink(name, target, sizeof target - 1);
		if (n < 0)
			return failed(name);
		target[n] = 0;
		next = replace(target, from, to);
	} else {
		next = replace(name, from, to);
	}
	if (!next || !strcmp(next, links ? target : name)) {
		free(next);
		return 0;
	}
	if (!links && !lstat(next, &other) && (keep || (ask && !confirmed(next)))) {
		if (verbose)
			printf("Skipping existing file: '%s'\n", next);
		free(next);
		return 0;
	}
	if (!dry) {
		if (links ? unlink(name) || symlink(next, name) : rename(name, next)) {
			failed(name);
			if (links && lstat(name, &other))
				symlink(target, name);
			free(next);
			return -1;
		}
	}
	if (verbose)
		printf(links ? "%s: '%s' -> '%s'\n" : "%s'%s' -> '%s'\n", links ? name : "", links ? target : name, next);
	free(next);
	return 1;
}

int main(int argc, char **argv)
{
	int c, done = 0, errors = 0;
	while ((c = getopt(argc, argv, "+ailnosv")) != -1)
		switch (c) {
		case 'a': all = 1; break;
		case 'i': ask = 1; keep = 0; break;
		case 'l': last = 1; break;
		case 'n': dry = 1; break;
		case 'o': keep = 1; ask = 0; break;
		case 's': links = 1; break;
		case 'v': verbose = 1; break;
		default: goto usage;
		}
	if (argc - optind < 3 || (all && last))
		goto usage;
	if (!strcmp(argv[optind], argv[optind + 1]))
		return 4;
	for (int i = optind + 2; i < argc; i++) {
		int r = one(argv[i], argv[optind], argv[optind + 1]);
		done += r > 0;
		errors += r < 0;
	}
	if (fflush(stdout))
		return 1;
	return errors ? done ? 2 : 1 : done ? 0 : 4;
usage:
	fprintf(stderr, "usage: rename [-ailnosv] FROM TO FILE...\n");
	return 1;
}
