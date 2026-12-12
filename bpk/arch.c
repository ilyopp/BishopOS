#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "source.h"

static char *section(const char *desc, const char *key, const char *sep)
{
	char *tag = fmt("%%%s%%\n", key), *p = strstr(desc, tag), *line, *e;
	struct buf b = { 0 };
	if (p && p != desc && p[-1] != '\n')
		p = NULL;
	if (p) {
		for (line = p + strlen(tag); *line && *line != '\n'; line = e + 1) {
			e = strchr(line, '\n');
			if (!e)
				e = line + strlen(line);
			if (b.len)
				bput(&b, sep, strlen(sep));
			bput(&b, line, e - line);
			if (!*e)
				break;
		}
	}
	free(tag);
	return b.s;
}

static int add_repo(struct buf *ix, const char *dir, const char *base)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int count = 0;
	if (!d)
		return -1;
	while ((e = readdir(d))) {
		char *path, *desc, *f[11];
		static const char *const keys[] = { "NAME", "VERSION", "ARCH", "DEPENDS", "PROVIDES", "CONFLICTS",
						    "FILENAME", "CSIZE", "SHA256SUM", "DESC", "PGPSIG" };
		struct fpkg p;
		int i;
		if (e->d_name[0] == '.')
			continue;
		path = fmt("%s/%s/desc", dir, e->d_name);
		desc = read_file(path);
		free(path);
		if (!desc)
			continue;
		for (i = 0; i < 11; i++)
			f[i] = section(desc, keys[i], " ");
		free(desc);
		if (f[0] && f[1] && f[6] && f[7] && f[8] && f[10] && strlen(f[8]) == 64 && !strchr(f[6], '/') &&
		    (!f[2] || !strcmp(f[2], "x86_64") || !strcmp(f[2], "any"))) {
			memset(&p, 0, sizeof p);
			for (i = 0; i < 11; i++)
				p.f[i] = f[i];
			p.f[F_URL] = fmt("%s/%s", base, f[6]);
			p.f[F_HASH] = fmt("sha256:%s", f[8]);
			ix_add(ix, &p);
			free(p.f[F_URL]);
			free(p.f[F_HASH]);
			count++;
		}
		for (i = 0; i < 11; i++)
			free(f[i]);
	}
	closedir(d);
	return count;
}

int arch_update(struct source *s, struct buf *ix, const char *tmp)
{
	int mi, ri;
	for (mi = 0; mi < s->nm; mi++)
		if (!s->m[mi].aur)
			keys_named(s->m[mi].keyname);
	for (mi = 0; mi < s->nm; mi++) {
		struct mirror *m = &s->m[mi];
		if (m->aur)
			continue;
		if (!strncmp(m->url, "http://", 7)) {
			warn("%s: Arch databases are not signed, use an https or file mirror", m->url);
			return -1;
		}
		for (ri = 0; ri < m->nargs; ri++) {
			char *base = fmt("%s/%s/os/x86_64", m->url, m->args[ri]), *url = fmt("%s/%s.db", base, m->args[ri]);
			char *db = fmt("%s/%s.db", tmp, m->args[ri]), *dir = fmt("%s/%s", tmp, m->args[ri]);
			char *argv[] = { "tar", "-xf", db, "-C", dir, NULL };
			mkdir_p(dir, 0755);
			if (fetch(url, db) || run(argv, NULL) || add_repo(ix, dir, base) < 0) {
				warn("%s: cannot read %s", s->name, url);
				return -1;
			}
			free(base);
			free(url);
			free(db);
			free(dir);
		}
	}
	for (mi = 0; mi < s->nm; mi++) {
		size_t before = ix->len;
		if (s->m[mi].aur && aur_update(&s->m[mi], ix, tmp) < 0) {
			ix->len = before;
			warn("%s: cannot read the AUR list from %s, keeping only the official packages", s->name,
			     s->m[mi].url);
		}
	}
	return 0;
}
