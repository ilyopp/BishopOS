#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define BLOCK 512
#define RECORD 10240

struct hdr {
	char name[100], mode[8], uid[8], gid[8], size[12], mtime[12], chksum[8], type;
	char linkname[100], magic[6], version[2], uname[32], gname[32], devmajor[8], devminor[8], prefix[155], pad[12];
};

struct member {
	char *path, *link;
	char type;
	unsigned long long size, mode, uid, gid;
	long long mtime;
	char uname[33], gname[33];
};

struct dirfix {
	char *path;
	unsigned long long mode, uid, gid;
	long long mtime;
};

struct hardlink {
	dev_t dev;
	ino_t ino;
	char *path;
};

static const char *prog = "tar";
static int verbose, fd = -1, status, same_owner = -1, strip;
static unsigned char pend[512];
static size_t pend_n, pend_off;
static long long force_mtime = -1, force_uid = -1, force_gid = -1;
static unsigned long long written;
static struct dirfix *dirs;
static size_t ndirs;
static struct hardlink *links;
static size_t nlinks;
static int warned_slash;
static mode_t cur_umask;
static dev_t arch_dev;
static ino_t arch_ino;

static int has_data(const struct member *m)
{
	return !strchr("123456", m->type);
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) {
		dprintf(2, "%s: memory exhausted\n", prog);
		exit(2);
	}
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	return memcpy(xmalloc(n), s, n);
}

static void finish_filter(unsigned long long drain);

static void fatal(const char *msg, const char *arg)
{
	finish_filter(4 << 20);
	if (arg)
		dprintf(2, "%s: %s: %s\n", prog, arg, msg);
	else
		dprintf(2, "%s: %s\n", prog, msg);
	exit(2);
}

static void cannot_open(const char *file)
{
	dprintf(2, "%s: %s: Cannot open: %s\n", prog, file, strerror(errno));
	dprintf(2, "%s: Error is not recoverable: exiting now\n", prog);
	exit(2);
}

static int done(void)
{
	if (status)
		dprintf(2, "%s: Exiting with failure status due to previous errors\n", prog);
	return status;
}

static void err(const char *msg, const char *arg)
{
	dprintf(2, "%s: %s: %s\n", prog, arg, msg);
	status = 2;
}

static int read_full(int f, void *buf, size_t n)
{
	size_t got = 0;
	if (f == fd && pend_off < pend_n) {
		got = pend_n - pend_off < n ? pend_n - pend_off : n;
		memcpy(buf, pend + pend_off, got);
		pend_off += got;
	}
	while (got < n) {
		ssize_t r = read(f, (char *)buf + got, n - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			fatal(strerror(errno), "read error");
		if (!r)
			break;
		got += r;
	}
	return got;
}

static void write_full(int f, const void *buf, size_t n)
{
	while (n) {
		ssize_t w = write(f, buf, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			fatal(strerror(errno), "write error");
		buf = (const char *)buf + w;
		n -= w;
	}
}

static const char *comp;
static pid_t filter_pid = -1, feeder_pid = -1;

static pid_t spawn(int in, int outfd, int other, const char *tool, const char *flag)
{
	char *argv[] = { (char *)tool, (char *)flag, NULL };
	pid_t pid = fork();
	if (pid < 0)
		fatal(strerror(errno), "fork");
	if (!pid) {
		signal(SIGPIPE, SIG_DFL);
		close(other);
		dup2(in, 0);
		dup2(outfd, 1);
		execvp(tool, argv);
		dprintf(2, "%s: %s: Cannot exec: %s\n", prog, tool, strerror(errno));
		_exit(2);
	}
	return pid;
}

static const char *detect(const unsigned char *b, size_t n)
{
	if (n >= 2 && b[0] == 0x1f && b[1] == 0x8b)
		return "gzip";
	if (n >= 6 && !memcmp(b, "\xfd" "7zXZ", 6))
		return "xz";
	if (n >= 4 && !memcmp(b, "\x28\xb5\x2f\xfd", 4))
		return "zstd";
	if (n >= 10 && !memcmp(b, "BZh", 3) && b[3] >= '1' && b[3] <= '9' &&
	    (!memcmp(b + 4, "\x31\x41\x59\x26\x53\x59", 6) || !memcmp(b + 4, "\x17\x72\x45\x38\x50\x90", 6)))
		return "bzip2";
	return NULL;
}

static int input_filter(int in)
{
	int p[2];
	if (!comp) {
		int n = read_full(in, pend, sizeof pend);
		comp = detect(pend, n);
		if (n > 0 && lseek(in, -n, SEEK_CUR) < 0) {
			if (!comp) {
				pend_n = n;
				return in;
			}
			if (pipe(p) < 0)
				fatal(strerror(errno), "pipe");
			feeder_pid = fork();
			if (feeder_pid < 0)
				fatal(strerror(errno), "fork");
			if (!feeder_pid) {
				char buf[65536];
				ssize_t k;
				close(p[0]);
				write_full(p[1], pend, n);
				while ((k = read(in, buf, sizeof buf)) > 0)
					write_full(p[1], buf, k);
				_exit(k < 0);
			}
			close(p[1]);
			close(in);
			in = p[0];
		}
		if (!comp)
			return in;
	}
	if (pipe(p) < 0)
		fatal(strerror(errno), "pipe");
	filter_pid = spawn(in, p[1], p[0], comp, "-dc");
	close(p[1]);
	close(in);
	return p[0];
}

static int output_filter(int outfd)
{
	int p[2];
	if (pipe(p) < 0)
		fatal(strerror(errno), "pipe");
	signal(SIGPIPE, SIG_IGN);
	filter_pid = spawn(p[0], outfd, p[1], comp, "-c");
	close(p[0]);
	if (outfd != 1)
		close(outfd);
	return p[1];
}

static void finish_filter(unsigned long long drain)
{
	int st;
	char buf[65536];
	pid_t pid = filter_pid;
	ssize_t k;
	if (pid < 0)
		return;
	filter_pid = -1;
	while (drain && (k = read(fd, buf, sizeof buf)) > 0)
		drain = (unsigned long long)k < drain ? drain - k : 0;
	close(fd);
	if (feeder_pid > 0) {
		while (waitpid(feeder_pid, &st, 0) < 0 && errno == EINTR)
			;
		feeder_pid = -1;
		if (WIFEXITED(st) && WEXITSTATUS(st)) {
			dprintf(2, "%s: read error\n", prog);
			status = 2;
		}
	}
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	if (WIFEXITED(st) && WEXITSTATUS(st)) {
		dprintf(2, "%s: Child returned status %d\n", prog, WEXITSTATUS(st));
		status = 2;
	} else if (WIFSIGNALED(st) && WTERMSIG(st) != SIGPIPE) {
		dprintf(2, "%s: Child died with signal %d\n", prog, WTERMSIG(st));
		status = 2;
	}
}

static const char *by_suffix(const char *f)
{
	static const char *map[][2] = { { ".gz", "gzip" },  { ".tgz", "gzip" },  { ".xz", "xz" },
					{ ".txz", "xz" },   { ".zst", "zstd" },  { ".tzst", "zstd" },
					{ ".bz2", "bzip2" }, { ".tbz2", "bzip2" } };
	size_t i, l = strlen(f);
	for (i = 0; i < sizeof map / sizeof *map; i++) {
		size_t k = strlen(map[i][0]);
		if (l > k && !strcmp(f + l - k, map[i][0]))
			return map[i][1];
	}
	return NULL;
}

static char obuf[1 << 17];
static size_t olen;

static void out_flush(void)
{
	write_full(fd, obuf, olen);
	olen = 0;
}

static void out(const void *b, size_t n)
{
	if (olen + n > sizeof obuf)
		out_flush();
	if (n >= sizeof obuf) {
		write_full(fd, b, n);
		return;
	}
	memcpy(obuf + olen, b, n);
	olen += n;
}

static void put_block(const void *b)
{
	out(b, BLOCK);
	written += BLOCK;
}

static void octal(char *dst, size_t len, unsigned long long v)
{
	size_t i = len - 1;
	dst[i] = 0;
	while (i--) {
		dst[i] = '0' + (v & 7);
		v >>= 3;
	}
}

static int fits_octal(size_t len, unsigned long long v)
{
	return (len - 1) * 3 >= 64 || v < 1ULL << ((len - 1) * 3);
}

static void checksum(struct hdr *h)
{
	unsigned sum = 0;
	size_t i;
	memset(h->chksum, ' ', 8);
	for (i = 0; i < BLOCK; i++)
		sum += ((unsigned char *)h)[i];
	octal(h->chksum, 7, sum);
	h->chksum[7] = ' ';
}

static void pax_record(char **buf, size_t *len, const char *key, const char *val)
{
	size_t body = strlen(key) + strlen(val) + 3, n = body, d;
	for (;;) {
		char tmp[24];
		d = snprintf(tmp, sizeof tmp, "%zu", n);
		if (body + d == n)
			break;
		n = body + d;
	}
	*buf = realloc(*buf, *len + n + 1);
	if (!*buf)
		fatal("memory exhausted", NULL);
	sprintf(*buf + *len, "%zu %s=%s\n", n, key, val);
	*len += n;
}

static void write_header(const char *name, const char *link, char type, const struct stat *st, unsigned long long size)
{
	struct hdr h;
	char *pax = NULL;
	size_t paxlen = 0, nl = strlen(name), split = 0;
	unsigned long long uid = force_uid >= 0 ? (unsigned long long)force_uid : st->st_uid;
	unsigned long long gid = force_gid >= 0 ? (unsigned long long)force_gid : st->st_gid;
	long long mtime = force_mtime >= 0 ? force_mtime : (long long)st->st_mtime;
	int name_ok = nl <= 100;
	if (!name_ok && nl <= 256) {
		size_t i;
		for (i = nl - 1; i > 0; i--)
			if (name[i] == '/' && i <= 155 && nl - i - 1 <= 100 && nl - i - 1 > 0) {
				split = i;
				name_ok = 1;
				break;
			}
	}
	if (!name_ok)
		pax_record(&pax, &paxlen, "path", name);
	if (link && strlen(link) > 100)
		pax_record(&pax, &paxlen, "linkpath", link);
	if (!fits_octal(8, uid)) {
		char v[24];
		snprintf(v, sizeof v, "%llu", uid);
		pax_record(&pax, &paxlen, "uid", v);
	}
	if (!fits_octal(8, gid)) {
		char v[24];
		snprintf(v, sizeof v, "%llu", gid);
		pax_record(&pax, &paxlen, "gid", v);
	}
	if (mtime < 0 || !fits_octal(12, (unsigned long long)mtime)) {
		char v[24];
		snprintf(v, sizeof v, "%lld", mtime);
		pax_record(&pax, &paxlen, "mtime", v);
	}
	if (!fits_octal(12, size)) {
		char v[24];
		snprintf(v, sizeof v, "%llu", size);
		pax_record(&pax, &paxlen, "size", v);
	}
	if (pax) {
		size_t off;
		char pname[100];
		snprintf(pname, sizeof pname, "PaxHeaders/%.80s", strrchr(name, '/') ? strrchr(name, '/') + 1 : name);
		memset(&h, 0, sizeof h);
		memcpy(h.name, pname, strlen(pname));
		octal(h.mode, 8, 0644);
		octal(h.uid, 8, 0);
		octal(h.gid, 8, 0);
		octal(h.size, 12, paxlen);
		octal(h.mtime, 12, mtime < 0 ? 0 : (unsigned long long)mtime);
		h.type = 'x';
		memcpy(h.magic, "ustar", 6);
		memcpy(h.version, "00", 2);
		checksum(&h);
		put_block(&h);
		for (off = 0; off < paxlen; off += BLOCK) {
			char b[BLOCK] = { 0 };
			memcpy(b, pax + off, paxlen - off < BLOCK ? paxlen - off : BLOCK);
			put_block(b);
		}
		free(pax);
	}
	memset(&h, 0, sizeof h);
	if (split) {
		memcpy(h.prefix, name, split);
		memcpy(h.name, name + split + 1, nl - split - 1);
	} else {
		memcpy(h.name, name, nl < 100 ? nl : 100);
	}
	octal(h.mode, 8, st->st_mode & 07777);
	octal(h.uid, 8, fits_octal(8, uid) ? uid : 0);
	octal(h.gid, 8, fits_octal(8, gid) ? gid : 0);
	octal(h.size, 12, fits_octal(12, size) ? size : 0);
	octal(h.mtime, 12, mtime < 0 ? 0 : (unsigned long long)mtime);
	h.type = type;
	if (link)
		memcpy(h.linkname, link, strlen(link) < 100 ? strlen(link) : 100);
	memcpy(h.magic, "ustar", 6);
	memcpy(h.version, "00", 2);
	if (uid == 0)
		strcpy(h.uname, "root");
	if (gid == 0)
		strcpy(h.gname, "root");
	octal(h.devmajor, 8, 0);
	octal(h.devminor, 8, 0);
	checksum(&h);
	put_block(&h);
}

static int name_cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static const char *strip_prefix(const char *name)
{
	static char *last;
	const char *p = name, *cut = name;
	while (*p) {
		const char *e = strchr(p, '/');
		size_t l = e ? (size_t)(e - p) : strlen(p);
		if (p == name && !l)
			cut = p + 1;
		if (l == 2 && p[0] == '.' && p[1] == '.')
			cut = p + l + (e ? 1 : 0);
		if (!e)
			break;
		p = e + 1;
	}
	while (*cut == '/')
		cut++;
	if (cut != name) {
		size_t l = cut - name;
		if (!last || strlen(last) != l || strncmp(last, name, l)) {
			dprintf(2, "%s: Removing leading `%.*s' from member names\n", prog, (int)l, name);
			free(last);
			last = xmalloc(l + 1);
			memcpy(last, name, l);
			last[l] = 0;
		}
	}
	return cut;
}

static void add(const char *path, const char *name);

static void add_dir(const char *path, const char *name)
{
	DIR *d = opendir(path);
	struct dirent *e;
	char **v = NULL;
	size_t n = 0, cap = 0, i;
	if (!d) {
		err(strerror(errno), path);
		return;
	}
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			v = realloc(v, cap * sizeof *v);
			if (!v)
				fatal("memory exhausted", NULL);
		}
		v[n++] = xstrdup(e->d_name);
	}
	closedir(d);
	qsort(v, n, sizeof *v, name_cmp);
	for (i = 0; i < n; i++) {
		size_t pl = strlen(path), nl = strlen(name);
		char *p = xmalloc(pl + strlen(v[i]) + 2), *q = xmalloc(nl + strlen(v[i]) + 2);
		sprintf(p, "%s%s%s", path, pl && path[pl - 1] == '/' ? "" : "/", v[i]);
		sprintf(q, "%s%s%s", name, nl && name[nl - 1] == '/' ? "" : "/", v[i]);
		add(p, q);
		free(p);
		free(q);
		free(v[i]);
	}
	free(v);
}

static void add(const char *path, const char *name)
{
	struct stat st;
	char *arcname;
	const char *n = strip_prefix(name);
	while (n[0] == '.' && n[1] == '/')
		n += 2;
	if (lstat(path, &st) < 0) {
		err(strerror(errno), path);
		return;
	}
	if (!*n || !strcmp(n, "."))
		n = ".";
	if (S_ISDIR(st.st_mode)) {
		size_t l = strlen(n);
		arcname = xmalloc(l + 2);
		sprintf(arcname, "%s%s", n, n[l - 1] == '/' ? "" : "/");
		if (verbose)
			dprintf(verbose == 2 ? 2 : 1, "%s\n", arcname);
		write_header(arcname, NULL, '5', &st, 0);
		free(arcname);
		add_dir(path, n);
		return;
	}
	if (verbose)
		dprintf(verbose == 2 ? 2 : 1, "%s\n", n);
	if (S_ISLNK(st.st_mode)) {
		char target[4096];
		ssize_t l = readlink(path, target, sizeof target - 1);
		if (l < 0 || l == (ssize_t)sizeof target - 1) {
			err(l < 0 ? strerror(errno) : "symbolic link target too long", path);
			return;
		}
		target[l] = 0;
		write_header(n, target, '2', &st, 0);
		return;
	}
	if (!S_ISREG(st.st_mode)) {
		err("socket, device or fifo ignored", path);
		return;
	}
	if (arch_ino && st.st_dev == arch_dev && st.st_ino == arch_ino) {
		dprintf(2, "%s: %s: file is the archive; not dumped\n", prog, path);
		return;
	}
	if (st.st_nlink > 1) {
		size_t i;
		for (i = 0; i < nlinks; i++)
			if (links[i].dev == st.st_dev && links[i].ino == st.st_ino) {
				write_header(n, links[i].path, '1', &st, 0);
				return;
			}
	}
	{
		int in = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
		static char buf[RECORD * 4];
		unsigned long long left = st.st_size;
		if (in < 0) {
			err(strerror(errno), path);
			return;
		}
		if (st.st_nlink > 1) {
			struct hardlink *l = realloc(links, (nlinks + 1) * sizeof *links);
			if (!l)
				fatal("memory exhausted", NULL);
			links = l;
			links[nlinks].dev = st.st_dev;
			links[nlinks].ino = st.st_ino;
			links[nlinks++].path = xstrdup(n);
		}
		write_header(n, NULL, '0', &st, st.st_size);
		while (left) {
			size_t want = left < sizeof buf ? left : sizeof buf;
			size_t got = read_full(in, buf, want), pad;
			if (got < want) {
				err("file shrank by some bytes, padding with zeros", path);
				memset(buf + got, 0, want - got);
			}
			pad = (BLOCK - want % BLOCK) % BLOCK;
			memset(buf + want, 0, pad);
			out(buf, want + pad);
			written += want + pad;
			left -= want;
		}
		close(in);
	}
}

static void finish_archive(void)
{
	static char zero[RECORD];
	size_t pad;
	out(zero, 2 * BLOCK);
	written += 2 * BLOCK;
	pad = (RECORD - written % RECORD) % RECORD;
	out(zero, pad);
	out_flush();
}

static unsigned long long number(const char *p, size_t len)
{
	unsigned long long v = 0;
	size_t i = 0;
	if ((unsigned char)p[0] & 0x80) {
		if ((unsigned char)p[0] & 0x40)
			return (unsigned long long)-1;
		v = (unsigned char)p[0] & 0x3f;
		for (i = 1; i < len; i++) {
			if (v >> 55)
				return (unsigned long long)-1;
			v = v << 8 | (unsigned char)p[i];
		}
		return v;
	}
	while (i < len && (p[i] == ' ' || p[i] == 0))
		i++;
	for (; i < len && p[i] >= '0' && p[i] <= '7'; i++)
		v = v * 8 + (p[i] - '0');
	return v;
}

static int valid_checksum(const struct hdr *h)
{
	unsigned long long want = number(h->chksum, 8);
	unsigned usum = 0;
	int ssum = 0;
	size_t i;
	for (i = 0; i < BLOCK; i++) {
		unsigned char c = (i >= 148 && i < 156) ? ' ' : ((const unsigned char *)h)[i];
		usum += c;
		ssum += (signed char)c;
	}
	return want == usum || (long long)want == ssum;
}

static char *read_blob(unsigned long long size)
{
	char *b;
	unsigned long long padded = (size + BLOCK - 1) / BLOCK * BLOCK;
	if (size > 1 << 24)
		fatal("extended header too large", NULL);
	b = xmalloc(padded + 1);
	if ((unsigned long long)read_full(fd, b, padded) != padded)
		fatal("Unexpected EOF in archive", NULL);
	b[size] = 0;
	return b;
}

static void parse_pax(char *b, unsigned long long size, struct member *m)
{
	char *p = b, *end = b + size;
	while (p < end) {
		char *sp, *eq, *rec;
		unsigned long n = strtoul(p, &sp, 10);
		if (sp == p || *sp != ' ' || !n || n > (unsigned long)(end - p))
			break;
		rec = p;
		if (n < (unsigned long)(sp - rec) + 4)
			break;
		eq = memchr(sp + 1, '=', rec + n - sp - 1);
		if (eq && rec[n - 1] == '\n') {
			size_t kl = eq - sp - 1;
			char *val = eq + 1;
			rec[n - 1] = 0;
			if (kl == 4 && !strncmp(sp + 1, "path", 4)) {
				free(m->path);
				m->path = xstrdup(val);
			} else if (kl == 8 && !strncmp(sp + 1, "linkpath", 8)) {
				free(m->link);
				m->link = xstrdup(val);
			} else if (kl == 4 && !strncmp(sp + 1, "size", 4)) {
				m->size = strtoull(val, NULL, 10);
			} else if (kl == 5 && !strncmp(sp + 1, "mtime", 5)) {
				m->mtime = strtoll(val, NULL, 10);
			} else if (kl == 3 && !strncmp(sp + 1, "uid", 3)) {
				m->uid = strtoull(val, NULL, 10);
			} else if (kl == 3 && !strncmp(sp + 1, "gid", 3)) {
				m->gid = strtoull(val, NULL, 10);
			}
		}
		p = rec + n;
	}
}

static int next_member(struct member *m)
{
	struct hdr h;
	struct member ext = { 0 };
	int have_size = 0, have_mtime = 0, have_uid = 0, have_gid = 0, zeros = 0;
	ext.size = (unsigned long long)-1;
	ext.mtime = -1;
	ext.uid = ext.gid = (unsigned long long)-1;
	for (;;) {
		int got = read_full(fd, &h, BLOCK);
		size_t i;
		if (!got)
			return 0;
		if (got < BLOCK)
			fatal("Unexpected EOF in archive", NULL);
		for (i = 0; i < BLOCK && !((char *)&h)[i]; i++)
			;
		if (i == BLOCK) {
			if (++zeros == 2)
				return 0;
			continue;
		}
		if (zeros)
			zeros = 0;
		if (!valid_checksum(&h))
			fatal("This does not look like a tar archive", NULL);
		if (h.type == 'x' || h.type == 'g' || h.type == 'L' || h.type == 'K') {
			unsigned long long size = number(h.size, 12);
			char *b = read_blob(size);
			if (h.type == 'x') {
				parse_pax(b, size, &ext);
			} else if (h.type == 'L') {
				free(ext.path);
				ext.path = xstrdup(b);
			} else if (h.type == 'K') {
				free(ext.link);
				ext.link = xstrdup(b);
			}
			free(b);
			continue;
		}
		break;
	}
	have_size = ext.size != (unsigned long long)-1;
	have_mtime = ext.mtime != -1;
	have_uid = ext.uid != (unsigned long long)-1;
	have_gid = ext.gid != (unsigned long long)-1;
	memset(m, 0, sizeof *m);
	if (ext.path) {
		m->path = ext.path;
	} else {
		char buf[257];
		size_t pl = strnlen(h.prefix, 155), nl = strnlen(h.name, 100);
		if (pl && !memcmp(h.magic, "ustar", 6) && !memcmp(h.version, "00", 2)) {
			memcpy(buf, h.prefix, pl);
			buf[pl] = '/';
			memcpy(buf + pl + 1, h.name, nl);
			buf[pl + 1 + nl] = 0;
		} else {
			memcpy(buf, h.name, nl);
			buf[nl] = 0;
		}
		m->path = xstrdup(buf);
	}
	if (ext.link) {
		m->link = ext.link;
	} else {
		size_t ll = strnlen(h.linkname, 100);
		m->link = xmalloc(ll + 1);
		memcpy(m->link, h.linkname, ll);
		m->link[ll] = 0;
	}
	m->type = h.type ? h.type : '0';
	m->size = have_size ? ext.size : number(h.size, 12);
	m->mode = number(h.mode, 8);
	m->uid = have_uid ? ext.uid : number(h.uid, 8);
	m->gid = have_gid ? ext.gid : number(h.gid, 8);
	snprintf(m->uname, sizeof m->uname, "%.32s", h.uname);
	snprintf(m->gname, sizeof m->gname, "%.32s", h.gname);
	m->mtime = have_mtime ? ext.mtime : (long long)number(h.mtime, 12);
	if (!has_data(m))
		m->size = 0;
	if (m->size > 1ULL << 62)
		fatal("Archive contains a bogus member size", NULL);
	return 1;
}

static void skip_data(unsigned long long size)
{
	static char buf[RECORD];
	unsigned long long left = (size + BLOCK - 1) / BLOCK * BLOCK;
	while (left) {
		size_t want = left < sizeof buf ? left : sizeof buf;
		if ((size_t)read_full(fd, buf, want) != want)
			fatal("Unexpected EOF in archive", NULL);
		left -= want;
	}
}

static void mode_string(char *s, char type, unsigned long long mode)
{
	static const char rwx[] = "rwxrwxrwx";
	int i;
	s[0] = type == '5' ? 'd' : type == '2' ? 'l' : type == '3' ? 'c' : type == '4' ? 'b' : type == '6' ? 'p' : type == '1' ? 'h' : '-';
	for (i = 0; i < 9; i++)
		s[i + 1] = mode & (0400 >> i) ? rwx[i] : '-';
	if (mode & 04000)
		s[3] = s[3] == 'x' ? 's' : 'S';
	if (mode & 02000)
		s[6] = s[6] == 'x' ? 's' : 'S';
	if (mode & 01000)
		s[9] = s[9] == 'x' ? 't' : 'T';
	s[10] = 0;
}

static void list_line(const struct member *m)
{
	char mode[11], date[32], ug[80], user[34], group[34], size[24];
	time_t t = m->mtime;
	struct tm tm;
	int pad;
	if (!verbose) {
		printf("%s\n", m->path);
		return;
	}
	mode_string(mode, m->type, m->mode);
	localtime_r(&t, &tm);
	strftime(date, sizeof date, "%Y-%m-%d %H:%M", &tm);
	snprintf(user, sizeof user, "%llu", m->uid);
	snprintf(group, sizeof group, "%llu", m->gid);
	snprintf(ug, sizeof ug, "%s/%s", *m->uname ? m->uname : user, *m->gname ? m->gname : group);
	snprintf(size, sizeof size, "%llu", m->size);
	pad = 19 - (int)strlen(ug) - (int)strlen(size);
	printf("%s %s %*s%s %s %s", mode, ug, pad > 1 ? pad - 1 : 0, "", size, date, m->path);
	if (m->type == '2')
		printf(" -> %s", m->link);
	else if (m->type == '1')
		printf(" link to %s", m->link);
	putchar('\n');
}

static char *safe_name(const char *path, int quiet)
{
	const char *p = path, *s;
	char *out;
	int i;
	while (*p == '/') {
		if (!warned_slash && !quiet) {
			dprintf(2, "%s: Removing leading `/' from member names\n", prog);
			warned_slash = 1;
		}
		p++;
	}
	for (s = p; *s;) {
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (l == 2 && s[0] == '.' && s[1] == '.')
			return NULL;
		s += l;
		while (*s == '/')
			s++;
	}
	for (i = 0; i < strip; i++) {
		const char *e = strchr(p, '/');
		if (!e)
			return xstrdup("");
		p = e + 1;
		while (*p == '/')
			p++;
	}
	out = xstrdup(p);
	{
		size_t l = strlen(out);
		while (l > 1 && out[l - 1] == '/')
			out[--l] = 0;
	}
	return out;
}

static int parents_safe(const char *path, int create)
{
	char buf[4096];
	size_t i, l = strlen(path);
	struct stat st;
	if (l >= sizeof buf) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(buf, path, l + 1);
	for (i = 1; i < l; i++) {
		if (buf[i] != '/')
			continue;
		buf[i] = 0;
		if (lstat(buf, &st) == 0) {
			if (!S_ISDIR(st.st_mode)) {
				errno = S_ISLNK(st.st_mode) ? ELOOP : ENOTDIR;
				return -1;
			}
		} else if (errno == ENOENT && create) {
			if (mkdir(buf, 0755) < 0 && errno != EEXIST)
				return -1;
		} else {
			return -1;
		}
		buf[i] = '/';
	}
	return 0;
}

static void meta_times(int dfd, const char *path, const struct member *m)
{
	struct timespec ts[2];
	ts[0].tv_sec = ts[1].tv_sec = m->mtime;
	ts[0].tv_nsec = ts[1].tv_nsec = 0;
	utimensat(dfd, path, ts, path ? AT_SYMLINK_NOFOLLOW : 0);
}

static void set_meta_fd(int f, const char *path, const struct member *m)
{
	unsigned long long mode = m->mode & 07777;
	if (same_owner && fchown(f, m->uid, m->gid) < 0 && errno != EPERM)
		err(strerror(errno), path);
	if (!same_owner)
		mode &= ~(unsigned long long)cur_umask;
	if (fchmod(f, mode) < 0)
		err(strerror(errno), path);
	meta_times(f, NULL, m);
}

static void set_meta_link(const char *path, const struct member *m)
{
	if (same_owner && lchown(path, m->uid, m->gid) < 0 && errno != EPERM)
		err(strerror(errno), path);
	meta_times(AT_FDCWD, path, m);
}

static void add_dirfix(char *name, const struct member *m)
{
	struct dirfix *d = realloc(dirs, (ndirs + 1) * sizeof *dirs);
	if (!d)
		fatal("memory exhausted", NULL);
	dirs = d;
	dirs[ndirs].path = name;
	dirs[ndirs].mode = m->mode;
	dirs[ndirs].uid = m->uid;
	dirs[ndirs].gid = m->gid;
	dirs[ndirs++].mtime = m->mtime;
}

static void extract(struct member *m)
{
	char *name = safe_name(m->path, 0);
	struct stat st;
	if (!name) {
		err("Member name contains '..'", m->path);
		skip_data(has_data(m) ? m->size : 0);
		return;
	}
	if (!*name || !strcmp(name, ".")) {
		skip_data(has_data(m) ? m->size : 0);
		if (*name && m->type == '5') {
			add_dirfix(name, m);
		} else {
			free(name);
		}
		return;
	}	if (verbose > 1)
		list_line(m);

	if (verbose == 1)
		printf("%s\n", m->path);
	if (parents_safe(name, 1) < 0) {
		err(errno == ELOOP ? "Path traverses a symbolic link, refused" : strerror(errno), name);
		skip_data(has_data(m) ? m->size : 0);
		free(name);
		return;
	}
	if (m->type == '5') {
		if (lstat(name, &st) == 0 && !S_ISDIR(st.st_mode))
			unlink(name);
		if (mkdir(name, 0700) < 0 && errno != EEXIST) {
			err(strerror(errno), name);
			free(name);
			return;
		}
		add_dirfix(name, m);
		return;
	}
	if (m->type == '1') {
		char *target = safe_name(m->link, 1);
		struct stat ts;
		if (target && !strcmp(target, name)) {
			free(target);
			free(name);
			return;
		}
		if (!target || !*target || parents_safe(target, 0) < 0 || lstat(target, &ts) < 0 || S_ISLNK(ts.st_mode) ||
		    S_ISDIR(ts.st_mode)) {
			err("Cannot hard link to unsafe or missing target", name);
			free(target);
			free(name);
			return;
		}
		if (lstat(name, &st) == 0 && st.st_dev == ts.st_dev && st.st_ino == ts.st_ino) {
			free(target);
			free(name);
			return;
		}
		if (lstat(name, &st) == 0 && (S_ISDIR(st.st_mode) ? rmdir(name) : unlink(name)) < 0)
			err(strerror(errno), name);
		else if (link(target, name) < 0)
			err(strerror(errno), name);
		free(target);
		free(name);
		return;
	}
	if (lstat(name, &st) == 0) {
		if (S_ISDIR(st.st_mode)) {
			if (rmdir(name) < 0) {
				err(strerror(errno), name);
				skip_data(has_data(m) ? m->size : 0);
				free(name);
				return;
			}
		} else if (unlink(name) < 0) {
			err(strerror(errno), name);
			skip_data(has_data(m) ? m->size : 0);
			free(name);
			return;
		}
	}
	if (m->type == '2') {
		if (symlink(m->link, name) < 0)
			err(strerror(errno), name);
		else
			set_meta_link(name, m);
	} else if (m->type == '0' || m->type == '7') {
		static char buf[RECORD * 4];
		unsigned long long left = m->size, padded = (m->size + BLOCK - 1) / BLOCK * BLOCK;
		int out = open(name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		if (out < 0)
			err(strerror(errno), name);
		while (padded) {
			size_t want = padded < sizeof buf ? padded : sizeof buf;
			if ((size_t)read_full(fd, buf, want) != want)
				fatal("Unexpected EOF in archive", NULL);
			if (out >= 0)
				write_full(out, buf, left < want ? left : want);
			left -= left < want ? left : want;
			padded -= want;
		}
		if (out >= 0) {
			set_meta_fd(out, name, m);
			if (close(out) < 0)
				err(strerror(errno), name);
		}
	} else {
		err("Unsupported file type, skipped", name);
		skip_data(m->size);
	}
	free(name);
}

static void finish_dirs(void)
{
	size_t i = ndirs;
	while (i--) {
		struct member m = { 0 };
		m.mode = dirs[i].mode;
		m.uid = dirs[i].uid;
		m.gid = dirs[i].gid;
		m.mtime = dirs[i].mtime;
		if (strcmp(dirs[i].path, ".") && parents_safe(dirs[i].path, 0) < 0) {
			err("Path traverses a symbolic link, refused", dirs[i].path);
		} else {
			int d = open(dirs[i].path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			if (d >= 0) {
				set_meta_fd(d, dirs[i].path, &m);
				close(d);
			}
		}
		free(dirs[i].path);
	}
	free(dirs);
}

static void usage(void)
{
	dprintf(2, "usage: %s {c|x|t}[vf] [-f archive] [-C dir] [-zJ] [--zstd] [--strip-components=N] [--owner=N] [--group=N] [--mtime=@N] [file...]\n", prog);
	exit(2);
}

int main(int argc, char **argv)
{
	char mode = 0;
	const char *file = "-", *dir = NULL;
	int autocomp = 0;
	char **args = xmalloc((argc + 1) * sizeof *args);
	int nargs = 0, i;
	for (i = 1; i < argc; i++) {
		char *a = argv[i];
		if (i == 1 && a[0] != '-') {
			for (; *a; a++) {
				if (*a == 'c' || *a == 'x' || *a == 't')
					mode = *a;
				else if (*a == 'v')
					verbose++;
				else if (*a == 'f') {
					if (++i >= argc)
						usage();
					file = argv[i];
				} else if (*a == 'C') {
					if (++i >= argc)
						usage();
					dir = argv[i];
				} else if (*a == 'p')
					same_owner = 1;
				else if (*a == 'o')
					same_owner = 0;
				else if (*a == 'z')
					comp = "gzip";
				else if (*a == 'J')
					comp = "xz";
				else if (*a == 'j')
					comp = "bzip2";
				else if (*a == 'a')
					autocomp = 1;
				else {
					dprintf(2, "%s: invalid option -- '%c'\n", prog, *a);
					usage();
				}
			}
			continue;
		}
		if (!strcmp(a, "--")) {
			for (i++; i < argc; i++)
				args[nargs++] = argv[i];
			break;
		}
		if (a[0] == '-' && a[1] == '-') {
			if (!strncmp(a, "--strip-components=", 19))
				strip = atoi(a + 19);
			else if (!strncmp(a, "--owner=", 8))
				force_uid = atoll(a + 8);
			else if (!strncmp(a, "--group=", 8))
				force_gid = atoll(a + 8);
			else if (!strncmp(a, "--mtime=@", 9))
				force_mtime = atoll(a + 9);
			else if (!strcmp(a, "--numeric-owner"))
				;
			else if (!strcmp(a, "--no-same-owner"))
				same_owner = 0;
			else if (!strcmp(a, "--same-owner") || !strcmp(a, "--preserve-permissions"))
				same_owner = 1;
			else if (!strcmp(a, "--create"))
				mode = 'c';
			else if (!strcmp(a, "--extract"))
				mode = 'x';
			else if (!strcmp(a, "--list"))
				mode = 't';
			else if (!strcmp(a, "--verbose"))
				verbose++;
			else if (!strncmp(a, "--file=", 7))
				file = a + 7;
			else if (!strncmp(a, "--directory=", 12))
				dir = a + 12;
			else if (!strcmp(a, "--gzip") || !strcmp(a, "--gunzip") || !strcmp(a, "--ungzip"))
				comp = "gzip";
			else if (!strcmp(a, "--xz"))
				comp = "xz";
			else if (!strcmp(a, "--zstd"))
				comp = "zstd";
			else if (!strcmp(a, "--bzip2"))
				comp = "bzip2";
			else if (!strcmp(a, "--auto-compress"))
				autocomp = 1;
			else {
				dprintf(2, "%s: unrecognized option '%s'\n", prog, a);
				usage();
			}
			continue;
		}
		if (a[0] == '-' && a[1]) {
			for (a++; *a; a++) {
				if (*a == 'c' || *a == 'x' || *a == 't')
					mode = *a;
				else if (*a == 'v')
					verbose++;
				else if (*a == 'p')
					same_owner = 1;
				else if (*a == 'o')
					same_owner = 0;
				else if (*a == 'f' || *a == 'C') {
					const char *v = a[1] ? a + 1 : (++i < argc ? argv[i] : NULL);
					if (!v)
						usage();
					if (*a == 'f')
						file = v;
					else
						dir = v;
					break;
				} else if (*a == 'z') {
					comp = "gzip";
				} else if (*a == 'J') {
					comp = "xz";
				} else if (*a == 'j') {
					comp = "bzip2";
				} else if (*a == 'a') {
					autocomp = 1;
				} else {
					dprintf(2, "%s: invalid option -- '%c'\n", prog, *a);
					usage();
				}
			}
			continue;
		}
		args[nargs++] = a;
	}
	if (!mode) {
		dprintf(2, "%s: You must specify one of the '-ctx' options\n", prog);
		usage();
	}
	if (same_owner < 0)
		same_owner = getuid() == 0;
	cur_umask = umask(0);
	umask(cur_umask);
	if (mode == 'c') {
		if (!nargs)
			fatal("Cowardly refusing to create an empty archive", NULL);
		if (!comp && autocomp)
			comp = by_suffix(file);
		if (comp && strcmp(comp, "gzip"))
			fatal("only gzip can compress archives", comp);
		fd = strcmp(file, "-") ? open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : 1;
		if (fd < 0)
			cannot_open(file);
		if (verbose && fd == 1)
			verbose = 2;
		{
			struct stat as;
			if (fstat(fd, &as) == 0 && S_ISREG(as.st_mode)) {
				arch_dev = as.st_dev;
				arch_ino = as.st_ino;
			}
		}
		if (comp)
			fd = output_filter(fd);
		if (dir && chdir(dir) < 0)
			fatal(strerror(errno), dir);
		for (i = 0; i < nargs; i++) {
			size_t l = strlen(args[i]);
			while (l > 1 && args[i][l - 1] == '/')
				args[i][--l] = 0;
			add(args[i], args[i]);
		}
		finish_archive();
		if (filter_pid >= 0)
			finish_filter(0);
		else if (fd != 1 && close(fd) < 0)
			fatal(strerror(errno), file);
		return done();
	}
	fd = strcmp(file, "-") ? open(file, O_RDONLY | O_CLOEXEC) : 0;
	if (fd < 0)
		cannot_open(file);
	fd = input_filter(fd);
	if (dir && chdir(dir) < 0)
		fatal(strerror(errno), dir);
	{
		struct member m;
		char *found = nargs ? calloc(nargs, 1) : NULL;
		while (next_member(&m)) {
			int want = !nargs;
			for (i = 0; i < nargs && !want; i++) {
				size_t l = strlen(args[i]);
				if (l && !strncmp(m.path, args[i], l) && (!m.path[l] || m.path[l] == '/' || args[i][l - 1] == '/')) {
					want = 1;
					found[i] = 1;
				}
			}
			if (!want) {
				skip_data(has_data(&m) ? m.size : 0);
			} else if (mode == 't') {
				list_line(&m);
				skip_data(has_data(&m) ? m.size : 0);
			} else {
				extract(&m);
			}
			free(m.path);
			free(m.link);
		}
		if (mode == 'x')
			finish_dirs();
		for (i = 0; i < nargs; i++)
			if (!found[i]) {
				dprintf(2, "%s: %s: Not found in archive\n", prog, args[i]);
				status = 2;
			}
		free(found);
	}
	fflush(stdout);
	finish_filter(~0ull);
	return done();
}
