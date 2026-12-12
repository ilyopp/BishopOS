#include <crypt.h>
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <sha512.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAXMEM 256

static int split(char *s, char **f, int n)
{
	int i = 0;
	s[strcspn(s, "\n")] = 0;
	f[i++] = s;
	while (i < n && (s = strchr(s, ':'))) {
		*s++ = 0;
		f[i++] = s;
	}
	return i;
}

static int next_line(FILE *f, char *line, size_t size, char **v, int n)
{
	while (fgets(line, size, f)) {
		if (!strchr(line, '\n') && !feof(f)) {
			int c;
			while ((c = fgetc(f)) != EOF && c != '\n')
				;
			continue;
		}
		if (split(line, v, n) == n)
			return 0;
	}
	return -1;
}

static int number(const char *s, unsigned *out)
{
	char *e;
	unsigned long v;
	if (!*s)
		return -1;
	v = strtoul(s, &e, 10);
	if (*e || v > 0xffffffffUL)
		return -1;
	*out = v;
	return 0;
}

static struct passwd *find_pw(const char *name, uid_t uid)
{
	static struct passwd pw;
	static char line[4096];
	FILE *f = fopen("/etc/passwd", "r");
	char *v[7];
	unsigned id, gid;
	if (!f)
		return NULL;
	while (!next_line(f, line, sizeof line, v, 7)) {
		if (number(v[2], &id) || number(v[3], &gid))
			continue;
		if (name ? strcmp(v[0], name) : id != uid)
			continue;
		pw.pw_name = v[0];
		pw.pw_passwd = v[1];
		pw.pw_uid = id;
		pw.pw_gid = gid;
		pw.pw_gecos = v[4];
		pw.pw_dir = v[5];
		pw.pw_shell = v[6];
		fclose(f);
		return &pw;
	}
	fclose(f);
	return NULL;
}

struct passwd *getpwnam(const char *name)
{
	return find_pw(name, 0);
}

struct passwd *getpwuid(uid_t uid)
{
	return find_pw(NULL, uid);
}

static struct group *find_gr(const char *name, gid_t gid)
{
	static struct group gr;
	static char *mem[MAXMEM + 1];
	static char line[4096];
	FILE *f = fopen("/etc/group", "r");
	char *v[4], *m;
	unsigned id;
	int n = 0;
	if (!f)
		return NULL;
	while (!next_line(f, line, sizeof line, v, 4)) {
		if (number(v[2], &id))
			continue;
		if (name ? strcmp(v[0], name) : id != gid)
			continue;
		for (m = v[3]; *m && n < MAXMEM;) {
			mem[n++] = m;
			m += strcspn(m, ",");
			if (*m)
				*m++ = 0;
		}
		mem[n] = NULL;
		gr.gr_name = v[0];
		gr.gr_passwd = v[1];
		gr.gr_gid = id;
		gr.gr_mem = mem;
		fclose(f);
		return &gr;
	}
	fclose(f);
	return NULL;
}

struct group *getgrnam(const char *name)
{
	return find_gr(name, 0);
}

struct group *getgrgid(gid_t gid)
{
	return find_gr(NULL, gid);
}

int getgrouplist(const char *user, gid_t group, gid_t *groups, int *ngroups)
{
	FILE *f = fopen("/etc/group", "r");
	char *v[4], *m, line[4096];
	unsigned id;
	int n = 0, max = *ngroups, i;
	if (n < max)
		groups[n] = group;
	n++;
	while (f && !next_line(f, line, sizeof line, v, 4)) {
		if (number(v[2], &id) || id == group)
			continue;
		for (m = v[3]; *m;) {
			size_t l = strcspn(m, ",");
			if (l == strlen(user) && !strncmp(m, user, l)) {
				for (i = 0; i < n && i < max && groups[i] != id; i++)
					;
				if (i == n || i == max) {
					if (n < max)
						groups[n] = id;
					n++;
				}
				break;
			}
			m += l;
			m += *m == ',';
		}
	}
	if (f)
		fclose(f);
	*ngroups = n;
	return n > max ? -1 : n;
}

int initgroups(const char *user, gid_t group)
{
	gid_t g[MAXMEM];
	int n = MAXMEM;
	if (getgrouplist(user, group, g, &n) < 0)
		n = MAXMEM;
	return setgroups(n, g);
}

struct spwd *getspnam(const char *name)
{
	static struct spwd sp;
	static char line[4096];
	FILE *f = fopen("/etc/shadow", "r");
	char *v[2];
	if (!f)
		return NULL;
	while (fgets(line, sizeof line, f)) {
		if (split(line, v, 2) < 2 || strcmp(v[0], name))
			continue;
		v[1][strcspn(v[1], ":")] = 0;
		sp.sp_namp = v[0];
		sp.sp_pwdp = v[1];
		fclose(f);
		return &sp;
	}
	fclose(f);
	return NULL;
}

static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

static char *put64(char *o, unsigned a, unsigned b, unsigned c, int n)
{
	unsigned w = a << 16 | b << 8 | c;
	while (n--) {
		*o++ = b64[w & 63];
		w >>= 6;
	}
	return o;
}

static void repeat(struct sha512 *c, const unsigned char *s, size_t slen, size_t total)
{
	for (; total > slen; total -= slen)
		sha512_update(c, s, slen);
	sha512_update(c, s, total);
}

char *crypt(const char *key, const char *setting)
{
	static char out[128];
	static const unsigned char order[21][3] = {
		{ 0, 21, 42 }, { 22, 43, 1 }, { 44, 2, 23 }, { 3, 24, 45 }, { 25, 46, 4 }, { 47, 5, 26 }, { 6, 27, 48 },
		{ 28, 49, 7 }, { 50, 8, 29 }, { 9, 30, 51 }, { 31, 52, 10 }, { 53, 11, 32 }, { 12, 33, 54 }, { 34, 55, 13 },
		{ 56, 14, 35 }, { 15, 36, 57 }, { 37, 58, 16 }, { 59, 17, 38 }, { 18, 39, 60 }, { 40, 61, 19 }, { 62, 20, 41 },
	};
	struct sha512 c;
	unsigned char a[64], b[64], dp[64], ds[64];
	const char *salt;
	unsigned long rounds = 5000, r;
	size_t klen = strlen(key), slen, i;
	int custom = 0;
	char *o;
	if (strncmp(setting, "$6$", 3)) {
		errno = EINVAL;
		return NULL;
	}
	salt = setting + 3;
	if (!strncmp(salt, "rounds=", 7)) {
		char *e;
		rounds = strtoul(salt + 7, &e, 10);
		if (*e != '$' || e == salt + 7) {
			errno = EINVAL;
			return NULL;
		}
		rounds = rounds < 1000 ? 1000 : rounds > 999999999 ? 999999999 : rounds;
		custom = 1;
		salt = e + 1;
	}
	slen = strcspn(salt, "$:\n");
	if (slen > 16)
		slen = 16;
	if (klen > 4096) {
		errno = EINVAL;
		return NULL;
	}
	sha512_init(&c);
	sha512_update(&c, key, klen);
	sha512_update(&c, salt, slen);
	sha512_update(&c, key, klen);
	sha512_final(&c, b);
	sha512_init(&c);
	sha512_update(&c, key, klen);
	sha512_update(&c, salt, slen);
	repeat(&c, b, 64, klen);
	for (i = klen; i; i >>= 1)
		if (i & 1)
			sha512_update(&c, b, 64);
		else
			sha512_update(&c, key, klen);
	sha512_final(&c, a);
	sha512_init(&c);
	for (i = 0; i < klen; i++)
		sha512_update(&c, key, klen);
	sha512_final(&c, dp);
	sha512_init(&c);
	for (i = 0; i < 16u + a[0]; i++)
		sha512_update(&c, salt, slen);
	sha512_final(&c, ds);
	for (r = 0; r < rounds; r++) {
		sha512_init(&c);
		if (r & 1)
			repeat(&c, dp, 64, klen);
		else
			sha512_update(&c, a, 64);
		if (r % 3)
			sha512_update(&c, ds, slen);
		if (r % 7)
			repeat(&c, dp, 64, klen);
		if (r & 1)
			sha512_update(&c, a, 64);
		else
			repeat(&c, dp, 64, klen);
		sha512_final(&c, a);
	}
	o = out + (custom ? snprintf(out, 40, "$6$rounds=%lu$", rounds) : snprintf(out, 40, "$6$"));
	memcpy(o, salt, slen);
	o += slen;
	*o++ = '$';
	for (i = 0; i < 21; i++)
		o = put64(o, a[order[i][0]], a[order[i][1]], a[order[i][2]], 4);
	o = put64(o, 0, 0, a[63], 2);
	*o = 0;
	memset(a, 0, sizeof a);
	memset(b, 0, sizeof b);
	memset(dp, 0, sizeof dp);
	memset(&c, 0, sizeof c);
	return out;
}
