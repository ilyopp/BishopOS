#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HZ 100

struct proc {
	int pid, ppid, pgrp, sid, tty, tpgid, nice, threads;
	unsigned uid;
	char state;
	char comm[64];
	char cmd[4096];
	unsigned long utime, stime, start, vsize;
	long rss;
};

static double uptime;
static unsigned long boot, memtotal;
static int pw = 5, all, full, bsd_u, bsd_x, bsd_a, my_tty = -1;
static unsigned my_uid;

static double strtod_simple(const char *s)
{
	double v = 0, f = 0.1;
	while (*s >= '0' && *s <= '9')
		v = v * 10 + *s++ - '0';
	if (*s == '.')
		for (s++; *s >= '0' && *s <= '9'; s++, f /= 10)
			v += (*s - '0') * f;
	return v;
}

static ssize_t slurp(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY);
	ssize_t n;
	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return n;
}

static int load(int pid, struct proc *p)
{
	char path[64], buf[4096], *s, *e;
	ssize_t n;
	int i;
	memset(p, 0, sizeof *p);
	p->pid = pid;
	snprintf(path, sizeof path, "/proc/%d/stat", pid);
	if (slurp(path, buf, sizeof buf) < 0)
		return -1;
	s = strchr(buf, '(');
	e = strrchr(buf, ')');
	if (!s || !e)
		return -1;
	snprintf(p->comm, sizeof p->comm, "%.*s", (int)(e - s - 1), s + 1);
	s = e + 2;
	p->state = *s;
	s += 2;
	for (i = 4; i <= 24 && *s; i++) {
		long v = strtol(s, &e, 10);
		switch (i) {
		case 4: p->ppid = v; break;
		case 5: p->pgrp = v; break;
		case 6: p->sid = v; break;
		case 7: p->tty = v; break;
		case 8: p->tpgid = v; break;
		case 14: p->utime = v; break;
		case 15: p->stime = v; break;
		case 19: p->nice = v; break;
		case 20: p->threads = v; break;
		case 22: p->start = strtoul(s, &e, 10); break;
		case 23: p->vsize = strtoul(s, &e, 10); break;
		case 24: p->rss = v; break;
		}
		s = *e ? e + 1 : e;
	}
	snprintf(path, sizeof path, "/proc/%d/status", pid);
	if (slurp(path, buf, sizeof buf) > 0 && (s = strstr(buf, "\nUid:")))
		p->uid = strtoul(s + 5, NULL, 10);
	snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
	n = slurp(path, p->cmd, sizeof p->cmd);
	if (n > 0) {
		while (n > 0 && !p->cmd[n - 1])
			n--;
		for (i = 0; i < n; i++)
			if (!p->cmd[i])
				p->cmd[i] = ' ';
		p->cmd[n] = 0;
	} else {
		snprintf(p->cmd, sizeof p->cmd, "[%s]", p->comm);
	}
	return 0;
}

static void tty_name(int tty, char *buf, size_t size)
{
	int major = (tty >> 8) & 0xfff, minor = (tty & 0xff) | ((tty >> 12) & 0xfff00);
	if (!tty)
		snprintf(buf, size, "?");
	else if (major == 4 && minor < 64)
		snprintf(buf, size, "tty%d", minor);
	else if (major == 4)
		snprintf(buf, size, "ttyS%d", minor - 64);
	else if (major >= 136 && major <= 143)
		snprintf(buf, size, "pts/%d", (major - 136) * 256 + minor);
	else if (major == 5 && minor == 1)
		snprintf(buf, size, "console");
	else
		snprintf(buf, size, "%d,%d", major, minor);
}

static void user_name(unsigned uid, char *buf, size_t size)
{
	char data[8192], *line, *e;
	size_t len;
	if (slurp("/etc/passwd", data, sizeof data) > 0) {
		for (line = data; line && *line; line = e ? e + 1 : NULL) {
			e = strchr(line, '\n');
			len = strcspn(line, ":");
			char *u = strchr(line, ':');
			if (u && (u = strchr(u + 1, ':')) && strtoul(u + 1, NULL, 10) == uid) {
				snprintf(buf, size, "%.*s", (int)len, line);
				return;
			}
		}
	}
	if (uid == 0)
		snprintf(buf, size, "root");
	else
		snprintf(buf, size, "%u", uid);
}

static void cpu_time(unsigned long ticks, char *buf, size_t size, int bsd)
{
	unsigned long s = ticks / HZ;
	if (bsd)
		snprintf(buf, size, "%lu:%02lu", s / 60, s % 60);
	else if (s >= 86400)
		snprintf(buf, size, "%lu-%02lu:%02lu:%02lu", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
	else
		snprintf(buf, size, "%02lu:%02lu:%02lu", s / 3600, s / 60 % 60, s % 60);
}

static void start_time(struct proc *p, char *buf, size_t size)
{
	time_t t = boot + p->start / HZ, now = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(buf, size, now - t < 86400 ? "%H:%M" : "%b%d", &tm);
}

static void show(struct proc *p)
{
	char tty[32], tm[32], user[64], st[8], start[16];
	double secs = uptime - (double)p->start / HZ, cpu, mem;
	int n = 0;
	tty_name(p->tty, tty, sizeof tty);
	if (bsd_u) {
		user_name(p->uid, user, sizeof user);
		cpu = secs > 0 ? (p->utime + p->stime) * 100.0 / HZ / secs : 0;
		mem = memtotal ? p->rss * 4.0 * 100 / memtotal : 0;
		st[n++] = p->state;
		if (p->nice < 0)
			st[n++] = '<';
		if (p->nice > 0)
			st[n++] = 'N';
		if (p->pid == p->sid)
			st[n++] = 's';
		if (p->threads > 1)
			st[n++] = 'l';
		if (p->tty && p->pgrp == p->tpgid)
			st[n++] = '+';
		st[n] = 0;
		cpu_time(p->utime + p->stime, tm, sizeof tm, 1);
		start_time(p, start, sizeof start);
		printf("%-8.8s %*d %4.1f %4.1f %6lu %5lu %-8s %-4s %5s %6s %s\n", user, pw, p->pid, cpu, mem,
			p->vsize / 1024, (unsigned long)p->rss * 4, tty, st, start, tm, p->cmd);
	} else if (bsd_a || bsd_x) {
		st[n++] = p->state;
		if (p->pid == p->sid)
			st[n++] = 's';
		if (p->tty && p->pgrp == p->tpgid)
			st[n++] = '+';
		st[n] = 0;
		cpu_time(p->utime + p->stime, tm, sizeof tm, 1);
		printf("%*d %-8s %-4s %6s %s\n", pw, p->pid, tty, st, tm, p->cmd);
	} else if (full) {
		user_name(p->uid, user, sizeof user);
		cpu_time(p->utime + p->stime, tm, sizeof tm, 0);
		start_time(p, start, sizeof start);
		cpu = secs > 0 ? (p->utime + p->stime) * 100.0 / HZ / secs : 0;
		printf("%-8.8s %*d %*d %2d %-5s %-8s %8s %s\n", user, pw, p->pid, pw, p->ppid, (int)cpu, start, tty, tm, p->cmd);
	} else {
		cpu_time(p->utime + p->stime, tm, sizeof tm, 0);
		printf("%*d %-8s %8s %s\n", pw, p->pid, tty, tm, p->comm);
	}
}

static int cmp(const void *a, const void *b)
{
	return *(const int *)a - *(const int *)b;
}

int main(int argc, char **argv)
{
	static char buf[262144];
	char *s;
	struct proc p;
	struct dirent *e;
	DIR *d;
	int *pids = NULL, n = 0, cap = 0, i, j, *only = NULL, nonly = 0;
	for (i = 1; i < argc; i++) {
		s = argv[i];
		if (*s != '-') {
			for (; *s; s++) {
				if (*s == 'a') bsd_a = 1;
				else if (*s == 'u') bsd_u = 1;
				else if (*s == 'x') bsd_x = 1;
				else if (*s != 'w') {
					dprintf(2, "error: unsupported option (BSD syntax)\n");
					return 1;
				}
			}
			continue;
		}
		for (s++; *s; s++) {
			if (*s == 'e' || *s == 'A') {
				all = 1;
			} else if (*s == 'f') {
				full = 1;
			} else if (*s == 'p') {
				char *list = s[1] ? s + 1 : argv[++i], *t;
				if (!list) {
					dprintf(2, "error: list of process IDs must follow -p\n");
					return 1;
				}
				for (t = list; *t;) {
					only = realloc(only, (nonly + 1) * sizeof *only);
					if (!only)
						return 1;
					char *before = t;
					only[nonly++] = strtol(t, &t, 10);
					if (t == before) {
						dprintf(2, "error: process ID list syntax error\n");
						return 1;
					}
					while (*t == ',' || *t == ' ')
						t++;
				}
				break;
			} else {
				dprintf(2, "error: unsupported option -%c\n", *s);
				return 1;
			}
		}
	}
	if (slurp("/proc/uptime", buf, sizeof buf) > 0)
		uptime = strtod_simple(buf);
	if (slurp("/proc/stat", buf, sizeof buf) > 0 && (s = strstr(buf, "btime ")))
		boot = strtoul(s + 6, NULL, 10);
	if (slurp("/proc/meminfo", buf, sizeof buf) > 0 && (s = strstr(buf, "MemTotal:")))
		memtotal = strtoul(s + 9, NULL, 10);
	if (load(getpid(), &p) == 0)
		my_tty = p.tty;
	my_uid = getuid();
	d = opendir("/proc");
	if (!d) {
		dprintf(2, "ps: cannot open /proc\n");
		return 1;
	}
	while ((e = readdir(d))) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		if (n == cap) {
			cap = cap ? cap * 2 : 256;
			pids = realloc(pids, cap * sizeof *pids);
			if (!pids)
				return 1;
		}
		pids[n++] = atoi(e->d_name);
	}
	closedir(d);
	qsort(pids, n, sizeof *pids, cmp);
	for (i = n ? pids[n - 1] : 0, j = 0; i; i /= 10)
		j++;
	if (j > pw)
		pw = j;
	if (bsd_u)
		printf("USER     %*s %%CPU %%MEM    VSZ   RSS TTY      STAT START   TIME COMMAND\n", pw, "PID");
	else if (bsd_a || bsd_x)
		printf("%*s TTY      STAT   TIME COMMAND\n", pw, "PID");
	else if (full)
		printf("UID      %*s %*s  C STIME TTY          TIME CMD\n", pw, "PID", pw, "PPID");
	else
		printf("%*s TTY          TIME CMD\n", pw, "PID");
	for (i = 0; i < n; i++) {
		if (load(pids[i], &p) < 0)
			continue;
		if (nonly) {
			for (j = 0; j < nonly && only[j] != p.pid; j++)
				;
			if (j == nonly)
				continue;
		} else if (bsd_a || bsd_x || bsd_u) {
			if (!bsd_x && !p.tty)
				continue;
			if (!bsd_a && p.uid != my_uid)
				continue;
			if (!bsd_a && !bsd_x && p.tty != my_tty)
				continue;
		} else if (!all) {
			if (p.tty != my_tty || p.uid != my_uid || p.pid == 2 || p.ppid == 2)
				continue;
		}
		show(&p);
	}
	return 0;
}
