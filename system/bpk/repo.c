#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <curve25519.h>
#include <hash.h>
#include <sha256.h>
#include <sys/random.h>
#include <sys/stat.h>
#include "bpk.h"
#include "source.h"

#define MAGIC "bishop-index\n"
#define SIG_MAX 4096
#define INDEX_MAX (64ULL << 20)
#define PKG_MAX (4ULL << 30)

int repo_remote(const char *s)
{
	return !strncmp(s, "https://", 8) || !strncmp(s, "http://", 7) || !strncmp(s, "file://", 7);
}

char *repo_cache(const char *url)
{
	struct sha256 c;
	unsigned char d[32];
	char hex[65];
	sha256_init(&c);
	sha256_update(&c, url, strlen(url));
	sha256_final(&c, d);
	sha256_hex(d, hex);
	hex[16] = 0;
	return fmt("%s/" DB_DIR "/repos/%s", root, hex);
}

static int unhex(const char *s, unsigned char *out, size_t n)
{
	size_t i;
	for (i = 0; i < 2 * n; i++) {
		int c = s[i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
		if (v < 0)
			return -1;
		if (i & 1)
			out[i / 2] |= v;
		else
			out[i / 2] = v << 4;
	}
	return s[i] && s[i] != '\n' ? -1 : 0;
}

static void put_hex(struct buf *b, const unsigned char *p, size_t n)
{
	while (n--)
		bprintf(b, "%02x", *p++);
}

static const char *magic = MAGIC;

static char *message(unsigned long long date, const char *index, size_t *len)
{
	struct buf b = { 0 };
	bprintf(&b, "%sdate %llu\n", magic, date);
	bput(&b, index, strlen(index));
	*len = b.len;
	return b.s;
}

static int parse_sig(const char *text, unsigned long long *date, unsigned char sig[64])
{
	char *end;
	const char *s;
	if (strncmp(text, "date ", 5))
		return -1;
	errno = 0;
	*date = strtoull(text + 5, &end, 10);
	if (errno || end == text + 5 || *end != '\n' || strncmp(end + 1, "signature ", 10))
		return -1;
	s = end + 11;
	return unhex(s, sig, 64) || strcmp(s + 128, "\n") ? -1 : 0;
}

static int verify(const char *sigtext, const char *index, unsigned long long *date)
{
	unsigned char sig[64], pk[32];
	char *dir = fmt("%s/etc/bpk/keys/bishop", root), **names, *msg = NULL;
	int n = 0, i, ok = 0;
	size_t len;
	if (parse_sig(sigtext, date, sig) < 0) {
		free(dir);
		return -1;
	}
	names = dir_names(dir, &n);
	msg = message(*date, index, &len);
	for (i = 0; i < n; i++) {
		size_t l = strlen(names[i]);
		char *path, *key;
		if (l < 5 || strcmp(names[i] + l - 4, ".pub"))
			continue;
		path = fmt("%s/%s", dir, names[i]);
		key = read_file(path);
		if (key && !unhex(key, pk, 32) && !ed25519_verify(sig, msg, len, pk))
			ok = 1;
		free(key);
		free(path);
	}
	free_words(names, n);
	free(msg);
	free(dir);
	return ok ? 0 : -1;
}

static char *mirrors(const char *url)
{
	char *conf = fmt("%s/etc/bpk.conf", root), *text = read_file(conf), *line, *next, *found = NULL;
	size_t l = strlen(url);
	for (line = text; line && *line && !found; line = next) {
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = 0;
		line += strspn(line, " \t");
		if (strncmp(line, "repo", 4) || (line[4] != ' ' && line[4] != '\t'))
			continue;
		line += 4 + strspn(line + 4, " \t");
		if (!strncmp(line, url, l) && strchr(" \t", line[l]))
			found = xstrdup(line);
	}
	free(text);
	free(conf);
	return found ? found : xstrdup(url);
}

static int update_from(const char *url, const char *base)
{
	char *dir = repo_cache(url), *u_sig = fmt("%s/INDEX.sig", base), *u_ix = fmt("%s/INDEX", base);
	char *t_sig = fmt("%s/INDEX.sig.new", dir), *t_ix = fmt("%s/INDEX.new", dir), *p_date = fmt("%s/date", dir);
	char *p_ix = fmt("%s/INDEX", dir), *p_url = fmt("%s/url", dir), *sig = NULL, *ix = NULL, *old = NULL;
	unsigned long long date = 0;
	int ret = -1;
	mkdir_p(dir, 0755);
	if (fetch_max(u_sig, t_sig, SIG_MAX) || fetch_max(u_ix, t_ix, INDEX_MAX)) {
		warn("%s: download failed, the previous package list stays", base);
		goto out;
	}
	sig = read_file(t_sig);
	ix = read_file(t_ix);
	if (!sig || !ix || verify(sig, ix, &date) < 0) {
		warn("%s: the package list is not signed by a trusted key, it is ignored", base);
		goto out;
	}
	old = read_file(p_date);
	if (old && strtoull(old, NULL, 10) > date) {
		warn("%s: the package list is older than the one already accepted, it is ignored", base);
		goto out;
	}
	{
		char d[32];
		int n = snprintf(d, sizeof d, "%llu\n", date);
		write_atomic(p_ix, ix, strlen(ix));
		write_atomic(p_date, d, n);
		write_atomic(p_url, url, strlen(url));
	}
	if (verbose)
		printf("%s: package list updated\n", url);
	ret = 0;
out:
	unlink(t_sig);
	unlink(t_ix);
	free(sig);
	free(ix);
	free(old);
	free(dir);
	free(u_sig);
	free(u_ix);
	free(t_sig);
	free(t_ix);
	free(p_date);
	free(p_ix);
	free(p_url);
	return ret;
}

static int update_one_repo(const char *url)
{
	char *all = mirrors(url), *base, *save;
	int bad = -1;
	for (base = strtok_r(all, " \t", &save); base && bad; base = strtok_r(NULL, " \t", &save))
		if (repo_remote(base))
			bad = update_from(url, base);
	free(all);
	return bad;
}

static int each_remote(int (*fn)(const char *))
{
	char *conf = fmt("%s/etc/bpk.conf", root), *text = read_file(conf), *line, *next;
	int n = 0;
	for (line = text; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		while (*line == ' ' || *line == '\t')
			line++;
		if (strncmp(line, "repo", 4) || (line[4] != ' ' && line[4] != '\t'))
			continue;
		line += 5;
		while (*line == ' ' || *line == '\t')
			line++;
		line[strcspn(line, " \t")] = 0;
		if (repo_remote(line))
			n += fn(line);
	}
	free(text);
	free(conf);
	return n;
}

static int no_list(const char *url)
{
	char *dir = repo_cache(url), *ix = fmt("%s/INDEX", dir);
	int r = access(ix, F_OK) < 0;
	free(ix);
	free(dir);
	return r;
}

int repo_missing(void)
{
	return each_remote(no_list);
}

int repo_update_all(int *bad)
{
	char *conf = fmt("%s/etc/bpk.conf", root), *text = read_file(conf), *line, *next;
	int n = 0;
	for (line = text; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		while (*line == ' ' || *line == '\t')
			line++;
		if (strncmp(line, "repo", 4) || (line[4] != ' ' && line[4] != '\t'))
			continue;
		line += 5;
		while (*line == ' ' || *line == '\t')
			line++;
		line[strcspn(line, " \t")] = 0;
		if (!repo_remote(line))
			continue;
		n++;
		if (update_one_repo(line))
			*bad = 1;
	}
	free(text);
	free(conf);
	return n;
}

char *repo_fetch(const char *url, const char *sha)
{
	const char *name = strrchr(url, '/') + 1;
	char *dir = fmt("%s/" DB_DIR "/downloads", root), *dest = fmt("%s/%s", dir, name);
	char *first = fmt("%.*s", (int)(name - 1 - url), url), *all = mirrors(first), *base, *save;
	int bad = -1;
	mkdir_p(dir, 0755);
	for (base = strtok_r(all, " \t", &save); base && bad; base = strtok_r(NULL, " \t", &save)) {
		char *from = fmt("%s/%s", base, name), hex[65];
		if (repo_remote(base) && (bad = fetch_max(from, dest, PKG_MAX)))
			warn("%s: download failed", from);
		else if (!bad && (hash_file(dest, hex) < 0 || strcmp(hex, sha))) {
			warn("%s: does not match the signed list", from);
			unlink(dest);
			bad = -1;
		}
		free(from);
	}
	if (bad)
		die("%s: not available", name);
	free(first);
	free(all);
	free(dir);
	return dest;
}

static int read_seed(const char *path, unsigned char seed[32])
{
	char *text = read_file(path);
	int r = text ? unhex(text, seed, 32) : -1;
	if (text) {
		wipe(text, strlen(text));
		free(text);
	}
	return r;
}

int cmd_keygen(int argc, char **argv)
{
	unsigned char seed[32], pk[32];
	struct buf b = { 0 };
	int fd;
	if (argc != 1)
		die("usage: bpk keygen secret-key-file");
	if (getrandom(seed, sizeof seed, 0) != sizeof seed)
		die("no random numbers");
	fd = open(argv[0], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		die("%s: %s", argv[0], strerror(errno));
	put_hex(&b, seed, 32);
	bput(&b, "\n", 1);
	if (write(fd, b.s, b.len) != (ssize_t)b.len || fsync(fd) || close(fd)) {
		unlink(argv[0]);
		die("%s: cannot write", argv[0]);
	}
	wipe(b.s, b.len);
	b.len = 0;
	ed25519_public(pk, seed);
	wipe(seed, sizeof seed);
	put_hex(&b, pk, 32);
	printf("%s\n", b.s);
	free(b.s);
	return 0;
}

int cmd_sign(int argc, char **argv)
{
	unsigned char seed[32], pk[32], sig[64];
	unsigned long long date = time(NULL), was;
	char *ixp, *sigp, *ix, *old, *msg;
	struct buf b = { 0 };
	size_t len;
	struct stat st;
	if (argc != 2)
		die("usage: bpk sign secret-key-file repository-dir|file");
	if (read_seed(argv[0], seed) < 0)
		die("%s: not a bpk secret key", argv[0]);
	if (stat(argv[1], &st) == 0 && S_ISREG(st.st_mode)) {
		magic = "bishop-file\n";
		ixp = xstrdup(argv[1]);
	} else
		ixp = fmt("%s/INDEX", argv[1]);
	sigp = fmt("%s.sig", ixp);
	if (!(ix = read_file(ixp)))
		die("%s: %s", ixp, strerror(errno));
	if ((old = read_file(sigp)) && parse_sig(old, &was, sig) == 0 && was >= date)
		date = was + 1;
	ed25519_public(pk, seed);
	msg = message(date, ix, &len);
	ed25519_sign(sig, msg, len, seed, pk);
	wipe(seed, sizeof seed);
	bprintf(&b, "date %llu\nsignature ", date);
	put_hex(&b, sig, 64);
	bput(&b, "\n", 1);
	write_atomic(sigp, b.s, b.len);
	b.len = 0;
	put_hex(&b, pk, 32);
	printf("signed %s with key %.16s\n", ixp, b.s);
	free(b.s);
	free(msg);
	free(old);
	free(ix);
	free(ixp);
	free(sigp);
	return 0;
}

int cmd_verify(int argc, char **argv)
{
	char *sigp, *sig, *text;
	unsigned long long date;
	if (argc != 1)
		die("usage: bpk verify file");
	sigp = fmt("%s.sig", argv[0]);
	if (!(text = read_file(argv[0])) || !(sig = read_file(sigp)))
		die("%s: %s", text ? sigp : argv[0], strerror(errno));
	magic = "bishop-file\n";
	if (verify(sig, text, &date) < 0)
		die("%s: the signature is wrong or not made by a trusted key", argv[0]);
	printf("%s: good signature by a Bishop key\n", argv[0]);
	free(sig);
	free(text);
	free(sigp);
	return 0;
}
