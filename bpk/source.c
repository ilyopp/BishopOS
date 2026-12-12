#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "source.h"

struct source *sources;
int nsources;
char **pin_names, **pin_srcs, **holds;
int npins, nholds;
static const char *sys_root = "";

static int valid_source_name(const char *s)
{
	if (!*s || strlen(s) > 32)
		return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-'))
			return 0;
	return 1;
}

struct source *find_source(const char *name)
{
	int i;
	for (i = 0; i < nsources; i++)
		if (!strcmp(sources[i].name, name))
			return &sources[i];
	return NULL;
}

static void load_file(const char *rel);

void load_sources(void)
{
	static int loaded;
	if (loaded++)
		return;
	sys_root = root;
	load_file("etc/bpk.conf");
	load_file("etc/bpk/sources");
}

const char *pinned(const char *name)
{
	int i;
	load_sources();
	for (i = npins - 1; i >= 0; i--)
		if (!strcmp(pin_names[i], name)) {
			if (strcmp(pin_srcs[i], "bishop") && !find_source(pin_srcs[i]))
				die("pin %s %s: no source named %s", pin_names[i], pin_srcs[i], pin_srcs[i]);
			return pin_srcs[i];
		}
	return NULL;
}

int held(const char *spec)
{
	load_sources();
	return has_word(holds, nholds, spec);
}

static void load_file(const char *rel)
{
	char *conf = fmt("%s/%s", root, rel), *text = read_file(conf), *line, *next;
	int lineno = 0;
	for (line = text; line && *line; line = next) {
		char **w;
		int n;
		struct source *s;
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		lineno++;
		w = split_words(line, &n);
		if (n && !strcmp(w[0], "pin")) {
			if (n != 3)
				die("%s:%d: expected 'pin NAME SOURCE'", conf, lineno);
			pin_names = xrealloc(pin_names, (npins + 1) * sizeof *pin_names);
			pin_srcs = xrealloc(pin_srcs, (npins + 1) * sizeof *pin_srcs);
			pin_names[npins] = xstrdup(w[1]);
			pin_srcs[npins++] = xstrdup(w[2]);
		} else if (n && !strcmp(w[0], "hold")) {
			int i;
			if (n < 2)
				die("%s:%d: expected 'hold NAME...'", conf, lineno);
			holds = xrealloc(holds, (nholds + n) * sizeof *holds);
			for (i = 1; i < n; i++)
				holds[nholds++] = xstrdup(w[i]);
		}
		if (n && !strcmp(w[0], "source")) {
			if (n < 5)
				die("%s:%d: expected 'source NAME TYPE URL ARGS...'", conf, lineno);
			if (!valid_source_name(w[1]) || !strcmp(w[1], "bishop"))
				die("%s:%d: invalid source name %s", conf, lineno, w[1]);
			if (strcmp(w[2], "deb") && strcmp(w[2], "arch") && strcmp(w[2], "apk"))
				die("%s:%d: unknown source type %s (deb, arch or apk)", conf, lineno, w[2]);
			if (strncmp(w[3], "https://", 8) && strncmp(w[3], "http://", 7) && strncmp(w[3], "file:///", 8))
				die("%s:%d: %s is not an http, https or file URL", conf, lineno, w[3]);
			s = find_source(w[1]);
			if (!s) {
				sources = xrealloc(sources, (nsources + 1) * sizeof *sources);
				s = &sources[nsources++];
				memset(s, 0, sizeof *s);
				s->name = xstrdup(w[1]);
				s->type = xstrdup(w[2]);
			} else if (strcmp(s->type, w[2]))
				die("%s:%d: source %s already has type %s", conf, lineno, w[1], s->type);
			s->m = xrealloc(s->m, (s->nm + 1) * sizeof *s->m);
			s->m[s->nm].url = xstrdup(w[3]);
			{
				size_t l = strlen(s->m[s->nm].url);
				while (l > 8 && s->m[s->nm].url[l - 1] == '/')
					s->m[s->nm].url[--l] = 0;
			}
			s->m[s->nm].nargs = n - 4;
			s->m[s->nm].args = xmalloc((n - 4) * sizeof(char *));
			memcpy(s->m[s->nm].args, w + 4, (n - 4) * sizeof(char *));
			s->nm++;
			free(w[0]);
			free(w[1]);
			free(w[2]);
			free(w[3]);
			free(w);
			continue;
		}
		free_words(w, n);
	}
	free(text);
	free(conf);
}

char *source_dir(const struct source *s, const char *sub)
{
	return sub ? fmt("%s/var/lib/bpk/sources/%s/%s", sys_root, s->name, sub) :
		     fmt("%s/var/lib/bpk/sources/%s", sys_root, s->name);
}

char *key_dir(const struct source *s)
{
	return fmt("%s/etc/bpk/keys/%s", sys_root, s->name);
}

unsigned char *read_bin(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY);
	size_t cap = 1 << 16, n = 0;
	unsigned char *b;
	ssize_t r;
	if (fd < 0)
		return NULL;
	b = xmalloc(cap + 1);
	while ((r = read(fd, b + n, cap - n)) > 0)
		if ((n += r) == cap)
			b = xrealloc(b, (cap *= 2) + 1);
	close(fd);
	if (r < 0) {
		free(b);
		return NULL;
	}
	b[n] = 0;
	*len = n;
	return b;
}

static int hex_byte(const char *s)
{
	int v = 0, i;
	for (i = 0; i < 2; i++) {
		int c = s[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= c - '0';
		else if (c >= 'a' && c <= 'f')
			v |= c - 'a' + 10;
		else if (c >= 'A' && c <= 'F')
			v |= c - 'A' + 10;
		else
			return -1;
	}
	return v;
}

struct pgp_keyring *source_keys(struct source *s)
{
	char *dir = key_dir(s), *revoked;
	DIR *d;
	struct dirent *e;
	int n = 0;
	if (s->keys_loaded)
		return &s->keys;
	if (!(d = opendir(dir)))
		die("%s: no keys for source %s: %s", dir, s->name, strerror(errno));
	while ((e = readdir(d))) {
		size_t l = strlen(e->d_name), len;
		char *path;
		unsigned char *b;
		if (l < 5 || (strcmp(e->d_name + l - 4, ".asc") && strcmp(e->d_name + l - 4, ".gpg")))
			continue;
		path = fmt("%s/%s", dir, e->d_name);
		b = read_bin(path, &len);
		if (!b || pgp_keyring_load(&s->keys, b, len) < 0)
			warn("%s: not an OpenPGP keyring", path);
		else
			n++;
		free(b);
		free(path);
	}
	closedir(d);
	if (!n)
		die("%s: no OpenPGP keyring (*.asc or *.gpg) for source %s", dir, s->name);
	revoked = fmt("%s/revoked", dir);
	{
		char *text = read_file(revoked), *line, *next;
		for (line = text; line && *line; line = next) {
			unsigned char fpr[20];
			int i, ok = 1;
			next = strchr(line, '\n');
			if (next)
				*next++ = 0;
			while (*line == ' ' || *line == '\t')
				line++;
			if (!*line || *line == '#')
				continue;
			for (i = 0; i < 20 && ok; i++) {
				int v = hex_byte(line + 2 * i);
				if (v < 0)
					ok = 0;
				fpr[i] = v;
			}
			if (ok)
				pgp_keyring_revoke(&s->keys, fpr);
			else
				warn("%s: not a fingerprint: %s", revoked, line);
		}
		free(text);
	}
	free(revoked);
	free(dir);
	s->keys_loaded = 1;
	return &s->keys;
}

int fetch(const char *url, const char *dest)
{
	unlink(dest);
	if (!strncmp(url, "file://", 7)) {
		char *argv[] = { "cp", (char *)url + 7, (char *)dest, NULL };
		return run(argv, NULL);
	} else {
		char *argv[] = { "wget", "-q", "-O", (char *)dest, (char *)url, NULL };
		if (verbose)
			printf("fetching %s\n", url);
		return run(argv, NULL);
	}
}

int fetch_checked(const char *url, const char *dest, unsigned long long size, const char *sha256)
{
	struct stat st;
	char hex[65];
	if (fetch(url, dest)) {
		warn("%s: download failed", url);
		return -1;
	}
	if (stat(dest, &st) < 0 || (unsigned long long)st.st_size != size || hash_file(dest, hex) < 0 ||
	    strcmp(hex, sha256)) {
		unlink(dest);
		warn("%s: size or checksum does not match the signed index", url);
		return -1;
	}
	return 0;
}

size_t b64_decode(const char *in, unsigned char *out, size_t max)
{
	unsigned acc = 0;
	int bits = 0;
	size_t n = 0;
	for (; *in && *in != '='; in++) {
		int c = *in, v;
		if (c >= 'A' && c <= 'Z')
			v = c - 'A';
		else if (c >= 'a' && c <= 'z')
			v = c - 'a' + 26;
		else if (c >= '0' && c <= '9')
			v = c - '0' + 52;
		else if (c == '+')
			v = 62;
		else if (c == '/')
			v = 63;
		else if (c == '\n' || c == '\r' || c == ' ')
			continue;
		else
			return 0;
		acc = acc << 6 | v;
		if ((bits += 6) >= 8) {
			bits -= 8;
			if (n == max)
				return 0;
			out[n++] = acc >> bits;
		}
	}
	return n;
}

static int valid_word(const char *s, const char *extra)
{
	if (!s || !*s || *s == '.' || *s == '-' || strlen(s) > 200 || strstr(s, ".."))
		return 0;
	for (; *s; s++)
		if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
		      strchr("+._@-", *s) || strchr(extra, *s)))
			return 0;
	return 1;
}

int ix_add(struct buf *b, const struct fpkg *p)
{
	int i;
	if (!valid_word(p->f[F_NAME], "") || !valid_word(p->f[F_VERSION], ":~"))
		return -1;
	for (i = 0; i <= F_EXTRA; i++) {
		const unsigned char *s = (const unsigned char *)(p->f[i] ? p->f[i] : "");
		if (i)
			bput(b, "\t", 1);
		for (; *s; s++)
			bput(b, *s < 0x20 || *s == 0x7f ? " " : (const char *)s, 1);
	}
	bput(b, "\n", 1);
	return 0;
}

struct fpkg *read_index(const struct source *s, size_t *n)
{
	char *path = source_dir(s, "index"), *text = read_file(path);
	free(path);
	*n = 0;
	return text ? parse_index(text, n) : NULL;
}

struct fpkg *parse_index(char *text, size_t *n)
{
	char *line, *next;
	struct fpkg *v = NULL;
	size_t cap = 0;
	*n = 0;
	for (line = text; *line; line = next) {
		int i;
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		else
			next = line + strlen(line);
		if (!strchr(line, '\t'))
			continue;
		if (*n + 1 >= cap)
			v = xrealloc(v, (cap = cap ? 2 * cap : 4096) * sizeof *v);
		for (i = 0; i <= F_EXTRA; i++) {
			char *t = strchr(line, '\t');
			v[*n].f[i] = line;
			if (t)
				*t = 0, line = t + 1;
			else
				line += strlen(line);
		}
		(*n)++;
	}
	if (!v)
		v = xmalloc(sizeof *v);
	v[*n].f[0] = text;
	return v;
}

void free_index(struct fpkg *v, size_t n)
{
	if (v) {
		free(v[n].f[0]);
		free(v);
	}
}

static void update_one(struct source *s)
{
	char *dir = source_dir(s, NULL), *tmp, *ix_path;
	struct buf ix = { 0 };
	int r;
	size_t lines = 0, i;
	mkdir_p(dir, 0755);
	tmp = make_temp_dir(dir);
	if (!strcmp(s->type, "deb"))
		r = deb_update(s, &ix, tmp);
	else if (!strcmp(s->type, "arch"))
		r = arch_update(s, &ix, tmp);
	else
		r = apk_update(s, &ix, tmp);
	rm_rf(tmp);
	for (i = 0; i < ix.len; i++)
		lines += ix.s[i] == '\n';
	if (!r && !lines) {
		warn("%s: the source lists no package for this machine", s->name);
		r = -1;
	}
	if (r) {
		warn("%s: not updated, keeping the previous index", s->name);
	} else {
		ix_path = source_dir(s, "index");
		write_atomic(ix_path, ix.s, ix.len);
		printf("%s: %zu packages\n", s->name, lines);
		free(ix_path);
	}
	free(ix.s);
	free(tmp);
	free(dir);
}

int cmd_update(int argc, char **argv)
{
	int i;
	setup_db();
	lock_db();
	load_sources();
	if (!nsources)
		die("no source in /etc/bpk.conf (add 'source NAME TYPE URL ARGS...')");
	if (!argc)
		for (i = 0; i < nsources; i++)
			update_one(&sources[i]);
	for (i = 0; i < argc; i++) {
		struct source *s = find_source(argv[i]);
		if (!s)
			die("%s: no such source", argv[i]);
		update_one(s);
	}
	return 0;
}

int foreign_search(int argc, char **argv)
{
	int i, j;
	for (i = 0; i < nsources; i++) {
		size_t n, k;
		struct fpkg *v = read_index(&sources[i], &n);
		for (k = 0; k < n; k++) {
			for (j = 0; j < argc; j++)
				if (!strstr(v[k].f[F_NAME], argv[j]) && !strstr(v[k].f[F_DESC], argv[j]))
					break;
			if (j == argc)
				printf("%s/%s %s\n    %s\n", sources[i].name, v[k].f[F_NAME], v[k].f[F_VERSION], v[k].f[F_DESC]);
		}
		free_index(v, n);
	}
	return 0;
}

int foreign_info(const char *spec)
{
	static const char *const label[] = { "name", "version", "arch", "depends", "provides", "conflicts",
					      "url", "size", "hash", "desc" };
	char *slash = strchr(spec, '/'), *sname = xstrdup(spec);
	struct source *s;
	struct fpkg *v;
	size_t n, k;
	int i, found = 0;
	sname[slash - spec] = 0;
	load_sources();
	if (!(s = find_source(sname)))
		die("%s: no such source", sname);
	v = read_index(s, &n);
	for (k = 0; k < n; k++) {
		if (strcmp(v[k].f[F_NAME], slash + 1))
			continue;
		printf("source = %s\n", s->name);
		for (i = 0; i < F_EXTRA; i++)
			printf("%s = %s\n", label[i], v[k].f[i]);
		found = 1;
		break;
	}
	free_index(v, n);
	free(sname);
	if (!found)
		die("%s: not in the index of %s (try 'bpk update')", slash + 1, s->name);
	return 0;
}
