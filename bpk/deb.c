#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "source.h"

static long long days_from_civil(int y, int m, int d)
{
	y -= m <= 2;
	{
		int era = (y >= 0 ? y : y - 399) / 400;
		unsigned yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
		unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
		return (long long)era * 146097 + doe - 719468;
	}
}

static long long parse_date(const char *s)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	char *e;
	long d, y, h, mi, sec;
	int m;
	const char *comma = strchr(s, ',');
	if (comma)
		s = comma + 1;
	d = strtol(s, &e, 10);
	if (e == s || *e != ' ')
		return -1;
	s = e + 1;
	for (m = 0; m < 12 && strncmp(months + 3 * m, s, 3); m++)
		;
	if (m == 12 || s[3] != ' ')
		return -1;
	y = strtol(s + 4, &e, 10);
	if (*e != ' ')
		return -1;
	h = strtol(e + 1, &e, 10);
	if (*e != ':')
		return -1;
	mi = strtol(e + 1, &e, 10);
	if (*e != ':')
		return -1;
	sec = strtol(e + 1, &e, 10);
	if (d < 1 || d > 31 || y < 1970 || h < 0 || h > 23 || mi < 0 || mi > 59 || sec < 0 || sec > 60 ||
	    strncmp(e, " UTC", 4))
		return -1;
	return days_from_civil(y, m + 1, d) * 86400 + h * 3600 + mi * 60 + sec;
}

static char *field(char *stanza, const char *key)
{
	size_t kl = strlen(key);
	char *line = stanza;
	while (line && *line) {
		if (!strncmp(line, key, kl) && line[kl] == ':') {
			char *v = line + kl + 1, *e;
			while (*v == ' ')
				v++;
			e = strchr(v, '\n');
			return e ? fmt("%.*s", (int)(e - v), v) : xstrdup(v);
		}
		line = strchr(line, '\n');
		if (line)
			line++;
	}
	return NULL;
}

static void relation(struct buf *out, const char *list, int alternatives)
{
	char *copy = xstrdup(list ? list : ""), *group, *gnext;
	int first = !out->len;
	for (group = copy; group && *group; group = gnext) {
		char *alt, *anext;
		int afirst = 1;
		gnext = strchr(group, ',');
		if (gnext)
			*gnext++ = 0;
		for (alt = group; alt && *alt; alt = anext) {
			char name[256], op[3] = "", ver[256] = "";
			char *p = alt, *q;
			anext = alternatives ? strchr(alt, '|') : NULL;
			if (anext)
				*anext++ = 0;
			while (*p == ' ')
				p++;
			for (q = name; *p && *p != ' ' && *p != '(' && *p != ':' && q < name + sizeof name - 1;)
				*q++ = *p++;
			*q = 0;
			if (*p == ':')
				while (*p && *p != ' ' && *p != '(')
					p++;
			while (*p == ' ')
				p++;
			if (*p == '(') {
				p++;
				while (*p == ' ')
					p++;
				for (q = op; *p && strchr("<>=", *p) && q < op + 2;)
					*q++ = *p++;
				*q = 0;
				while (*p == ' ')
					p++;
				for (q = ver; *p && *p != ')' && *p != ' ' && q < ver + sizeof ver - 1;)
					*q++ = *p++;
				*q = 0;
				if (!strcmp(op, "<<"))
					strcpy(op, "<");
				else if (!strcmp(op, ">>"))
					strcpy(op, ">");
				else if (!strcmp(op, "<"))
					strcpy(op, "<=");
				else if (!strcmp(op, ">"))
					strcpy(op, ">=");
			}
			if (!*name)
				continue;
			if (!*op)
				*ver = 0;
			bput(out, afirst ? (first ? "" : " ") : "|", afirst && first ? 0 : 1);
			bprintf(out, "%s%s%s", name, *ver ? op : "", ver);
			afirst = first = 0;
		}
	}
	free(copy);
}

static int add_packages(struct buf *ix, char *text, const char *base)
{
	char *stanza = text, *next;
	int count = 0;
	for (; stanza && *stanza; stanza = next) {
		char *f[13];
		static const char *const keys[] = { "Package", "Version", "Architecture", "Depends", "Pre-Depends",
						    "Provides", "Conflicts", "Breaks", "Filename", "Size", "SHA256",
						    "Description", "Essential" };
		struct buf deps = { 0 }, prov = { 0 }, conf = { 0 };
		struct fpkg p;
		int i;
		next = strstr(stanza, "\n\n");
		if (next) {
			next[1] = 0;
			next += 2;
		}
		while (*stanza == '\n')
			stanza++;
		if (!*stanza)
			continue;
		for (i = 0; i < 13; i++)
			f[i] = field(stanza, keys[i]);
		if (f[0] && f[1] && f[2] && f[8] && f[9] && f[10] && (!strcmp(f[2], "amd64") || !strcmp(f[2], "all")) &&
		    !strstr(f[8], "..") && f[8][0] != '/') {
			relation(&deps, f[4], 1);
			relation(&deps, f[3], 1);
			relation(&prov, f[5], 0);
			relation(&conf, f[6], 0);
			relation(&conf, f[7], 0);
			memset(&p, 0, sizeof p);
			p.f[F_NAME] = f[0];
			p.f[F_VERSION] = f[1];
			p.f[F_ARCH] = f[2];
			p.f[F_DEPENDS] = deps.s;
			p.f[F_PROVIDES] = prov.s;
			p.f[F_CONFLICTS] = conf.s;
			p.f[F_URL] = fmt("%s/%s", base, f[8]);
			p.f[F_SIZE] = f[9];
			p.f[F_HASH] = fmt("sha256:%s", f[10]);
			p.f[F_DESC] = f[11];
			p.f[F_EXTRA] = f[12] && !strcmp(f[12], "yes") ? "essential" : NULL;
			ix_add(ix, &p);
			free(p.f[F_URL]);
			free(p.f[F_HASH]);
			count++;
		}
		for (i = 0; i < 13; i++)
			free(f[i]);
		free(deps.s);
		free(prov.s);
		free(conf.s);
	}
	return count;
}

static int release_entry(const char *rel, const char *path, char *sha, unsigned long long *size)
{
	const char *p = strstr(rel, "\nSHA256:");
	size_t pl = strlen(path);
	if (!p)
		return -1;
	p = strchr(p + 1, '\n');
	while (p && p[1] == ' ') {
		const char *h, *name, *e;
		char *end;
		unsigned long long sz;
		for (h = p + 1; *h == ' '; h++)
			;
		for (e = h; *e && *e != ' ' && *e != '\n'; e++)
			;
		sz = strtoull(e, &end, 10);
		for (name = end; *name == ' '; name++)
			;
		if (e - h == 64 && end != e && !strncmp(name, path, pl) && (name[pl] == '\n' || !name[pl])) {
			memcpy(sha, h, 64);
			sha[64] = 0;
			*size = sz;
			return 0;
		}
		p = strchr(p + 1, '\n');
	}
	return -1;
}

static int fresh(char *text, const char *url, const char *suite, const char *seen, struct buf *dates)
{
	char *sname = field(text, "Suite"), *code = field(text, "Codename"), *date = field(text, "Date"), *line;
	char *key = fmt("%s ", url);
	long long t = date ? parse_date(date) : -1, old = -1;
	int ok = (sname && !strcmp(sname, suite)) || (code && !strcmp(code, suite));
	if (!ok)
		warn("%s: signed for suite %s, not %s", url, sname ? sname : "?", suite);
	else if (t < 0) {
		warn("%s: no valid Date field", url);
		ok = 0;
	}
	for (line = (char *)seen; ok && line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
		if (!strncmp(line, key, strlen(key)))
			old = strtoll(line + strlen(key), NULL, 10);
	if (ok && t < old) {
		warn("%s: older than the copy already seen (replayed or stale mirror)", url);
		ok = 0;
	}
	if (ok)
		bprintf(dates, "%s%lld\n", key, t);
	free(sname);
	free(code);
	free(date);
	free(key);
	return ok ? 0 : -1;
}

int deb_update(struct source *s, struct buf *ix, const char *tmp)
{
	char *dpath = source_dir(s, "dates"), *seen = read_file(dpath);
	struct buf dates = { 0 };
	int mi, ci;
	for (mi = 0; mi < s->nm; mi++) {
		struct mirror *m = &s->m[mi];
		char *url = fmt("%s/dists/%s/InRelease", m->url, m->args[0]), *path = fmt("%s/InRelease", tmp);
		char *text = NULL, *until;
		unsigned char *raw;
		size_t len, tlen;
		if (m->nargs < 2) {
			warn("%s: a deb source needs a suite and at least one component", s->name);
			return -1;
		}
		if (fetch(url, path) || !(raw = read_bin(path, &len))) {
			warn("%s: cannot download", url);
			return -1;
		}
		if (pgp_verify_clear(keys_named(m->keyname), (char *)raw, len, &text, &tlen)) {
			warn("%s: no valid signature from the keys of %s", url, m->keyname);
			free(raw);
			return -1;
		}
		free(raw);
		if (fresh(text, url, m->args[0], seen, &dates)) {
			free(text);
			return -1;
		}
		until = field(text, "Valid-Until");
		if (until) {
			long long t = parse_date(until);
			if (t < 0 || t < (long long)time(NULL)) {
				warn("%s: expired on %s (an old copy, or a wrong clock)", url, until);
				free(until);
				free(text);
				return -1;
			}
			free(until);
		}
		for (ci = 1; ci < m->nargs; ci++) {
			static const char *const ext[][2] = { { ".xz", "xz" }, { ".gz", "gzip" }, { "", NULL } };
			char sha[65], *rel = NULL, *purl, *packed, *plain = fmt("%s/Packages", tmp), *ptext = NULL;
			unsigned long long size = 0;
			int e, bad;
			for (e = 0; e < 3; e++) {
				free(rel);
				rel = fmt("%s/binary-amd64/Packages%s", m->args[ci], ext[e][0]);
				if (!release_entry(text, rel, sha, &size))
					break;
			}
			purl = fmt("%s/dists/%s/%s", m->url, m->args[0], rel);
			packed = e < 2 ? fmt("%s/Packages%s", tmp, ext[e][0]) : xstrdup(plain);
			bad = e == 3 || fetch_checked(purl, packed, size, sha);
			if (!bad && e < 2) {
				char *argv[] = { (char *)ext[e][1], "-dc", packed, NULL };
				bad = run(argv, plain);
			}
			if (bad || !(ptext = read_file(plain))) {
				warn("%s: cannot get %s", s->name, purl);
				free(text);
				return -1;
			}
			add_packages(ix, ptext, m->url);
			free(ptext);
			free(rel);
			free(purl);
			free(packed);
			free(plain);
		}
		free(text);
		free(url);
		free(path);
	}
	save_dates(dpath, seen, &dates);
	free(dates.s);
	free(seen);
	free(dpath);
	return 0;
}
