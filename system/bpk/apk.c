#include <dirent.h>
#include <hash.h>
#include <pk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <x509.h>
#include "source.h"

static int members(const char *file, const char *tmp, unsigned long long *off, int max)
{
	char *out = fmt("%s/members", tmp), *text, *p;
	char *argv[] = { "gzip", "--members", (char *)file, NULL };
	int n = 0;
	if (run(argv, out) || !(text = read_file(out))) {
		free(out);
		return -1;
	}
	for (p = text; *p && n < max; p = strchr(p, '\n') + 1) {
		off[n++] = strtoull(p, NULL, 10);
		if (!strchr(p, '\n'))
			break;
	}
	free(text);
	unlink(out);
	free(out);
	return n;
}

static int write_part(const char *path, const unsigned char *p, size_t n)
{
	FILE *f = fopen(path, "w");
	int ok = f && fwrite(p, 1, n, f) == n;
	if (f && fclose(f))
		ok = 0;
	return ok ? 0 : -1;
}

static int untar(const char *archive, const char *dir)
{
	char *argv[] = { "tar", "-xzf", (char *)archive, "-C", (char *)dir, NULL };
	mkdir_p(dir, 0755);
	return run(argv, NULL);
}

static int revoked_key(const char *kd, const char *name, const char *kpath)
{
	char *rpath = fmt("%s/revoked", kd), *list = read_file(rpath), hex[65], *line, *next;
	int found = 0, hashed = hash_file(kpath, hex) == 0;
	for (line = list; line && *line && !found; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		else
			next = line + strlen(line);
		{
			size_t l = strlen(line);
			while (l && (line[l - 1] == ' ' || line[l - 1] == '\t' || line[l - 1] == '\r'))
				line[--l] = 0;
			while (*line == ' ' || *line == '\t')
				line++;
		}
		found = !strcmp(line, name) || (hashed && !strcasecmp(line, hex));
	}
	free(list);
	free(rpath);
	return found;
}

int apk_check_signature(const char *keyname, const unsigned char *data, size_t len, unsigned long long sigend,
			const char *tmp)
{
	char *part = fmt("%s/sig.tar.gz", tmp), *dir = fmt("%s/sig", tmp), *kd = key_dir(keyname);
	DIR *d;
	struct dirent *e;
	int ok = -1;
	if (sigend >= len || write_part(part, data, sigend) || untar(part, dir) || !(d = opendir(dir))) {
		free(part);
		free(dir);
		free(kd);
		return -1;
	}
	while (ok && (e = readdir(d))) {
		const char *key;
		int alg;
		char *kpath, *pem, *sigpath, *b, *end;
		unsigned char *der, *sig, digest[HASH_MAX];
		size_t derlen, siglen;
		struct x509 k;
		if (!strncmp(e->d_name, ".SIGN.RSA.", 10))
			key = e->d_name + 10, alg = HASH_SHA1;
		else if (!strncmp(e->d_name, ".SIGN.RSA256.", 13))
			key = e->d_name + 13, alg = HASH_SHA256;
		else
			continue;
		if (!*key || key[0] == '.')
			continue;
		kpath = fmt("%s/%s", kd, key);
		pem = read_file(kpath);
		if (pem && revoked_key(kd, key, kpath)) {
			warn("%s: signed with the revoked key %s", keyname, key);
			free(pem);
			pem = NULL;
		}
		free(kpath);
		if (!pem)
			continue;
		b = strstr(pem, "-----BEGIN PUBLIC KEY-----");
		end = b ? strstr(b, "-----END PUBLIC KEY-----") : NULL;
		if (!end) {
			free(pem);
			continue;
		}
		*end = 0;
		der = xmalloc(strlen(b));
		derlen = b64_decode(b + 26, der, strlen(b));
		sigpath = fmt("%s/%s", dir, e->d_name);
		sig = read_bin(sigpath, &siglen);
		hash_once(alg, data + sigend, len - sigend, digest);
		if (sig && !x509_public_key(&k, der, derlen) && k.key_type == KEY_RSA && k.keylen >= 256 &&
		    !rsa_verify(k.key, k.keylen, k.rsa_e, k.rsa_elen, 0, alg, digest, sig, siglen))
			ok = 0;
		free(sig);
		free(sigpath);
		free(der);
		free(pem);
	}
	closedir(d);
	rm_rf(dir);
	unlink(part);
	free(part);
	free(dir);
	free(kd);
	return ok;
}

static void relation(struct buf *deps, struct buf *conf, const char *list)
{
	int n, i;
	char **w = split_words(list ? list : "", &n);
	for (i = 0; i < n; i++) {
		struct buf *b = w[i][0] == '!' ? conf : deps;
		const char *atom = w[i][0] == '!' ? w[i] + 1 : w[i];
		if (b && *atom) {
			if (b->len)
				bput(b, " ", 1);
			bput(b, atom, strlen(atom));
		}
	}
	free_words(w, n);
}

static void add_index(struct buf *ix, char *text, const char *base)
{
	char *rec = text, *next;
	for (; rec && *rec; rec = next) {
		char *line, *lnext, *f[128] = { 0 };
		struct buf deps = { 0 }, prov = { 0 }, conf = { 0 };
		unsigned char ctl[64];
		next = strstr(rec, "\n\n");
		if (next) {
			*next = 0;
			next += 2;
		}
		for (line = rec; line && *line; line = lnext) {
			lnext = strchr(line, '\n');
			if (lnext)
				*lnext++ = 0;
			if (line[0] && line[1] == ':' && (unsigned char)line[0] < 128)
				f[(int)line[0]] = line + 2;
		}
		if (f['P'] && f['V'] && f['C'] && f['S'] && !strncmp(f['C'], "Q1", 2) && !strchr(f['P'], '/') &&
		    !strchr(f['V'], '/') && b64_decode(f['C'] + 2, ctl, sizeof ctl) == 20 && (!f['A'] || !strcmp(f['A'], "x86_64") ||
										 !strcmp(f['A'], "noarch"))) {
			struct fpkg p;
			char hex[41];
			int i;
			for (i = 0; i < 20; i++)
				snprintf(hex + 2 * i, 3, "%02x", ctl[i]);
			relation(&deps, &conf, f['D']);
			relation(&prov, NULL, f['p']);
			memset(&p, 0, sizeof p);
			p.f[F_NAME] = f['P'];
			p.f[F_VERSION] = f['V'];
			p.f[F_ARCH] = f['A'];
			p.f[F_DEPENDS] = deps.s;
			p.f[F_PROVIDES] = prov.s;
			p.f[F_CONFLICTS] = conf.s;
			p.f[F_URL] = fmt("%s/%s-%s.apk", base, f['P'], f['V']);
			p.f[F_SIZE] = f['S'];
			p.f[F_HASH] = fmt("sha1ctl:%s", hex);
			p.f[F_DESC] = f['T'];
			p.f[F_EXTRA] = f['i'];
			ix_add(ix, &p);
			free(p.f[F_URL]);
			free(p.f[F_HASH]);
		}
		free(deps.s);
		free(prov.s);
		free(conf.s);
	}
}

static unsigned long long octal(const unsigned char *p, int n)
{
	unsigned long long v = 0;
	for (; n > 0 && (*p == ' ' || *p == '0'); p++, n--)
		;
	for (; n > 0 && *p >= '0' && *p <= '7'; p++, n--)
		v = v * 8 + (*p - '0');
	return v;
}

static long long index_time(const char *gz, const char *tmp)
{
	char *plain = fmt("%s/rest.tar", tmp);
	char *argv[] = { "gzip", "-dc", (char *)gz, NULL };
	unsigned char *t = NULL;
	size_t len = 0, off = 0;
	long long r = -1;
	if (!run(argv, plain) && (t = read_bin(plain, &len)))
		while (off + 512 <= len && t[off]) {
			unsigned long long size = octal(t + off + 124, 12);
			if (!strncmp((char *)t + off, "APKINDEX", 100)) {
				r = (long long)octal(t + off + 136, 12);
				break;
			}
			if (size > len)
				break;
			off += 512 + (size + 511) / 512 * 512;
		}
	free(t);
	unlink(plain);
	free(plain);
	return r;
}

int apk_update(struct source *s, struct buf *ix, const char *tmp)
{
	char *dpath = source_dir(s, "dates"), *seen = read_file(dpath), *line;
	struct buf dates = { 0 };
	int mi, ri;
	for (mi = 0; mi < s->nm; mi++) {
		struct mirror *m = &s->m[mi];
		for (ri = 0; ri < m->nargs; ri++) {
			char *base = fmt("%s/%s/x86_64", m->url, m->args[ri]), *url = fmt("%s/APKINDEX.tar.gz", base);
			char *file = fmt("%s/APKINDEX.tar.gz", tmp), *rest = fmt("%s/rest.tar.gz", tmp);
			char *dir = fmt("%s/index", tmp), *ipath = fmt("%s/APKINDEX", dir), *text = NULL;
			unsigned long long off[4];
			unsigned char *data = NULL;
			size_t len;
			int bad = fetch(url, file) || !(data = read_bin(file, &len)) || members(file, tmp, off, 4) != 2 ||
				  apk_check_signature(m->keyname, data, len, off[0], tmp) || write_part(rest, data + off[0], len - off[0]) ||
				  untar(rest, dir) || !(text = read_file(ipath));
			free(data);
			if (bad) {
				warn("%s: %s has no valid signature from the keys of %s", s->name, url, m->keyname);
				goto fail;
			}
			{
				long long t = index_time(rest, tmp), old = -1;
				size_t ul = strlen(url);
				for (line = seen; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
					if (!strncmp(line, url, ul) && line[ul] == ' ')
						old = strtoll(line + ul + 1, NULL, 10);
				if (t < 0 || t < old) {
					warn(t < 0 ? "%s: no APKINDEX in the signed archive" :
						     "%s: older than the copy already seen (replayed or stale mirror)", url);
					free(text);
					goto fail;
				}
				bprintf(&dates, "%s %lld\n", url, t);
			}
			add_index(ix, text, base);
			free(text);
			rm_rf(dir);
			free(base);
			free(url);
			free(file);
			free(rest);
			free(dir);
			free(ipath);
		}
	}
	save_dates(dpath, seen, &dates);
	free(dates.s);
	free(seen);
	free(dpath);
	return 0;
fail:
	free(dates.s);
	free(seen);
	free(dpath);
	return -1;
}
