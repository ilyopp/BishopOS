#include <sys/wait.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const char *__progname;

void _Exit(int code)
{
	_exit(code);
}

void abort(void)
{
	signal(SIGABRT, SIG_DFL);
	kill(getpid(), SIGABRT);
	_exit(127);
}

void __assert_fail(const char *expr, const char *file, int line, const char *func)
{
	fflush(NULL);
	dprintf(2, "%s: %s:%d: %s: Assertion `%s' failed.\n", __progname, file, line, func, expr);
	abort();
}

int system(const char *cmd)
{
	struct sigaction ign, oint, oquit;
	sigset_t chld, omask;
	pid_t pid;
	int st;
	if (!cmd)
		return access("/bin/bsh", X_OK) == 0;
	fflush(NULL);
	memset(&ign, 0, sizeof ign);
	ign.sa_handler = SIG_IGN;
	sigaction(SIGINT, &ign, &oint);
	sigaction(SIGQUIT, &ign, &oquit);
	sigemptyset(&chld);
	sigaddset(&chld, SIGCHLD);
	sigprocmask(SIG_BLOCK, &chld, &omask);
	pid = fork();
	if (pid == 0) {
		char *argv[] = { "sh", "-c", (char *)cmd, NULL };
		sigaction(SIGINT, &oint, NULL);
		sigaction(SIGQUIT, &oquit, NULL);
		sigprocmask(SIG_SETMASK, &omask, NULL);
		execve("/bin/bsh", argv, environ);
		_exit(127);
	}
	st = -1;
	if (pid > 0)
		while (waitpid(pid, &st, 0) < 0)
			if (errno != EINTR) {
				st = -1;
				break;
			}
	sigaction(SIGINT, &oint, NULL);
	sigaction(SIGQUIT, &oquit, NULL);
	sigprocmask(SIG_SETMASK, &omask, NULL);
	return st;
}

char *realpath(const char *path, char *out)
{
	char cur[4096], link[4096], rest[4096], *p, *q;
	size_t len;
	ssize_t n;
	int links = 0;
	if (!path || !*path) {
		errno = path ? ENOENT : EINVAL;
		return NULL;
	}
	if (*path == '/') {
		cur[0] = 0;
	} else if (!getcwd(cur, sizeof cur)) {
		return NULL;
	} else if (!strcmp(cur, "/")) {
		cur[0] = 0;
	}
	if (strlen(path) >= sizeof rest) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	strcpy(rest, path);
	p = rest;
	while (*p) {
		while (*p == '/')
			p++;
		if (!*p)
			break;
		q = p;
		while (*q && *q != '/')
			q++;
		len = q - p;
		if (len == 1 && p[0] == '.') {
			p = q;
			continue;
		}
		if (len == 2 && p[0] == '.' && p[1] == '.') {
			char *s = strrchr(cur, '/');
			if (s)
				*s = 0;
			p = q;
			continue;
		}
		if (strlen(cur) + len + 2 > sizeof cur) {
			errno = ENAMETOOLONG;
			return NULL;
		}
		strcat(cur, "/");
		strncat(cur, p, len);
		n = readlink(cur, link, sizeof link - 1);
		if (n >= 0) {
			if (++links > 40) {
				errno = ELOOP;
				return NULL;
			}
			link[n] = 0;
			if (n + strlen(q) + 1 > sizeof rest) {
				errno = ENAMETOOLONG;
				return NULL;
			}
			memmove(rest + n, q, strlen(q) + 1);
			memcpy(rest, link, n);
			p = rest;
			if (link[0] == '/')
				cur[0] = 0;
			else
				*strrchr(cur, '/') = 0;
			continue;
		}
		if (errno != EINVAL)
			return NULL;
		p = q;
	}
	if (!cur[0])
		strcpy(cur, "/");
	if (!out && !(out = malloc(strlen(cur) + 1)))
		return NULL;
	strcpy(out, cur);
	return out;
}

int atoi(const char *s)
{
	int n = 0, neg = 0;
	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == '-' || *s == '+')
		neg = *s++ == '-';
	while (*s >= '0' && *s <= '9')
		n = n * 10 + *s++ - '0';
	return neg ? -n : n;
}

char *getenv(const char *name)
{
	size_t len = strlen(name);
	char **e;
	if (!environ)
		return NULL;
	for (e = environ; *e; e++)
		if (!strncmp(*e, name, len) && (*e)[len] == '=')
			return *e + len + 1;
	return NULL;
}

static char **own_env;

static int env_valid(const char *name)
{
	if (!name || !*name || strchr(name, '=')) {
		errno = EINVAL;
		return 0;
	}
	return 1;
}

int unsetenv(const char *name)
{
	size_t len;
	char **e, **w;
	if (!env_valid(name))
		return -1;
	if (!environ)
		return 0;
	len = strlen(name);
	for (e = w = environ; *e; e++)
		if (strncmp(*e, name, len) || (*e)[len] != '=')
			*w++ = *e;
	*w = NULL;
	return 0;
}

int setenv(const char *name, const char *value, int overwrite)
{
	size_t len, n = 0, vl;
	char *s, **e;
	if (!env_valid(name))
		return -1;
	if (getenv(name) && !overwrite)
		return 0;
	len = strlen(name);
	vl = strlen(value);
	s = malloc(len + vl + 2);
	if (!s)
		return -1;
	memcpy(s, name, len);
	s[len] = '=';
	memcpy(s + len + 1, value, vl + 1);
	if (environ)
		for (e = environ; *e; e++, n++)
			if (!strncmp(*e, name, len) && (*e)[len] == '=') {
				*e = s;
				return 0;
			}
	if (environ != own_env) {
		char **v = malloc((n + 2) * sizeof *v);
		if (!v) {
			free(s);
			return -1;
		}
		if (n)
			memcpy(v, environ, n * sizeof *v);
		own_env = environ = v;
	} else {
		char **v = realloc(own_env, (n + 2) * sizeof *v);
		if (!v) {
			free(s);
			return -1;
		}
		own_env = environ = v;
	}
	environ[n] = s;
	environ[n + 1] = NULL;
	return 0;
}

static unsigned long parse_int(const char *s, char **end, int base, int *neg, int *over)
{
	const char *start = s;
	unsigned long n = 0;
	int any = 0, d;
	*neg = *over = 0;
	while (*s == ' ' || (*s >= '\t' && *s <= '\r'))
		s++;
	if (*s == '-' || *s == '+')
		*neg = *s++ == '-';
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') &&
	    ((s[2] >= '0' && s[2] <= '9') || ((s[2] | 32) >= 'a' && (s[2] | 32) <= 'f'))) {
		s += 2;
		base = 16;
	} else if (base == 0) {
		base = *s == '0' ? 8 : 10;
	}
	if (base < 2 || base > 36) {
		errno = EINVAL;
		if (end)
			*end = (char *)start;
		return 0;
	}
	for (;; s++) {
		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (*s >= 'a' && *s <= 'z')
			d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'Z')
			d = *s - 'A' + 10;
		else
			break;
		if (d >= base)
			break;
		if (n > (~0UL - d) / base)
			*over = 1;
		n = n * base + d;
		any = 1;
	}
	if (end)
		*end = (char *)(any ? s : start);
	return n;
}

unsigned long strtoul(const char *s, char **end, int base)
{
	int neg, over;
	unsigned long n = parse_int(s, end, base, &neg, &over);
	if (over) {
		errno = ERANGE;
		return ~0UL;
	}
	return neg ? -n : n;
}

long strtol(const char *s, char **end, int base)
{
	int neg, over;
	unsigned long n = parse_int(s, end, base, &neg, &over);
	if (over || n > (neg ? 0x8000000000000000UL : 0x7fffffffffffffffUL)) {
		errno = ERANGE;
		return neg ? (long)0x8000000000000000UL : 0x7fffffffffffffffL;
	}
	return neg ? (long)-n : (long)n;
}

long long strtoll(const char *s, char **end, int base)
{
	return strtol(s, end, base);
}

unsigned long long strtoull(const char *s, char **end, int base)
{
	return strtoul(s, end, base);
}

long strtoimax(const char *s, char **end, int base)
{
	return strtol(s, end, base);
}

unsigned long strtoumax(const char *s, char **end, int base)
{
	return strtoul(s, end, base);
}

long atol(const char *s)
{
	return strtol(s, NULL, 10);
}

long long atoll(const char *s)
{
	return strtol(s, NULL, 10);
}

double atof(const char *s)
{
	return strtod(s, NULL);
}

int abs(int v)
{
	return v < 0 ? (int)-(unsigned)v : v;
}

long labs(long v)
{
	return v < 0 ? (long)-(unsigned long)v : v;
}

long long llabs(long long v)
{
	return v < 0 ? (long long)-(unsigned long long)v : v;
}

void *bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	const char *b = base;
	size_t lo = 0, hi = n, mid;
	int c;
	while (lo < hi) {
		mid = lo + (hi - lo) / 2;
		c = cmp(key, b + mid * size);
		if (!c)
			return (void *)(b + mid * size);
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

static unsigned long seed = 1;

int rand(void)
{
	seed = seed * 6364136223846793005UL + 1442695040888963407UL;
	return (int)(seed >> 33);
}

void srand(unsigned s)
{
	seed = s;
}

static void swap(char *a, char *b, size_t size)
{
	char t;
	while (size--) {
		t = *a;
		*a++ = *b;
		*b++ = t;
	}
}

static void merge(char *base, char *tmp, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	size_t h = n / 2, i = 0, j = h, k = 0;
	if (n < 2)
		return;
	if (n == 2) {
		if (cmp(base, base + size) > 0)
			swap(base, base + size, size);
		return;
	}
	merge(base, tmp, h, size, cmp);
	merge(base + h * size, tmp, n - h, size, cmp);
	while (i < h && j < n) {
		if (cmp(base + j * size, base + i * size) < 0)
			memcpy(tmp + k++ * size, base + j++ * size, size);
		else
			memcpy(tmp + k++ * size, base + i++ * size, size);
	}
	while (i < h)
		memcpy(tmp + k++ * size, base + i++ * size, size);
	memcpy(base, tmp, k * size);
}

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	char *tmp;
	size_t i, j;
	if (n < 2)
		return;
	tmp = malloc(n * size);
	if (tmp) {
		merge(base, tmp, n, size, cmp);
		free(tmp);
		return;
	}
	for (i = 1; i < n; i++)
		for (j = i; j > 0 && cmp((char *)base + (j - 1) * size, (char *)base + j * size) > 0; j--)
			swap((char *)base + (j - 1) * size, (char *)base + j * size, size);
}
