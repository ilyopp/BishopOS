#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

struct proc {
	int pid, nice, prio, uid;
	char state, comm[64];
	unsigned long long ticks, prev, vsize, rss;
	double cpu;
};

static struct proc *procs, *old;
static int nprocs, nold, sort_mem, rows = 24, cols = 80;
static long page_kib = 4, hz = 100;

static int slurp(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t r = fd < 0 ? -1 : read(fd, buf, n - 1);
	if (fd >= 0)
		close(fd);
	if (r < 0)
		return -1;
	buf[r] = 0;
	return (int)r;
}

static unsigned long long field(const char *buf, const char *name)
{
	const char *p = strstr(buf, name);
	return p ? strtoull(p + strlen(name), NULL, 10) : 0;
}

static void scan(void)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	int cap = 0;
	free(old);
	old = procs;
	nold = nprocs;
	procs = NULL;
	nprocs = 0;
	while (d && (e = readdir(d))) {
		char path[300], buf[1024], *p;
		struct proc pr;
		int i, pid = atoi(e->d_name);
		struct stat st;
		if (pid <= 0)
			continue;
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		if (slurp(path, buf, sizeof buf) < 0 || !(p = strrchr(buf, ')')))
			continue;
		memset(&pr, 0, sizeof pr);
		pr.pid = pid;
		snprintf(pr.comm, sizeof pr.comm, "%.*s", (int)(p - strchr(buf, '(') - 1), strchr(buf, '(') + 1);
		pr.state = p[2];
		p += 3;
		for (i = 4; i < 14; i++)
			p = strchr(p + 1, ' ');
		pr.ticks = strtoull(p + 1, &p, 10);
		pr.ticks += strtoull(p + 1, &p, 10);
		strtoull(p + 1, &p, 10);
		strtoull(p + 1, &p, 10);
		pr.prio = (int)strtol(p + 1, &p, 10);
		pr.nice = (int)strtol(p + 1, &p, 10);
		strtoull(p + 1, &p, 10);
		strtoull(p + 1, &p, 10);
		strtoull(p + 1, &p, 10);
		pr.vsize = strtoull(p + 1, &p, 10) / 1024;
		pr.rss = strtoull(p + 1, &p, 10) * (unsigned long long)page_kib;
		snprintf(path, sizeof path, "/proc/%d", pid);
		pr.uid = stat(path, &st) == 0 ? (int)st.st_uid : 0;
		for (i = 0; i < nold; i++)
			if (old[i].pid == pid) {
				pr.prev = old[i].ticks;
				break;
			}
		if (i == nold)
			pr.prev = pr.ticks;
		if (nprocs == cap && !(procs = realloc(procs, (cap = cap * 2 + 128) * sizeof *procs)))
			exit(1);
		procs[nprocs++] = pr;
	}
	if (d)
		closedir(d);
}

static int cmp(const void *a, const void *b)
{
	const struct proc *x = a, *y = b;
	if (sort_mem)
		return x->rss < y->rss ? 1 : x->rss > y->rss ? -1 : x->pid - y->pid;
	return x->cpu < y->cpu ? 1 : x->cpu > y->cpu ? -1 : x->pid - y->pid;
}

static unsigned long long cpu_total(unsigned long long *idle)
{
	char buf[512], *p;
	unsigned long long v, t = 0;
	int i;
	slurp("/proc/stat", buf, sizeof buf);
	p = buf + 3;
	for (i = 0; i < 8; i++) {
		v = strtoull(p, &p, 10);
		if (i == 3 || i == 4)
			*idle += v;
		t += v;
	}
	return t;
}

static void show(double secs, unsigned long long dt, unsigned long long didle, int batch)
{
	char buf[4096], up[64], load[64], user[16];
	time_t now = time(NULL);
	struct tm tm;
	unsigned long long total, freem, avail, buffers, cached;
	int i, run = 0, slp = 0, shown;
	long upsecs;
	slurp("/proc/uptime", up, sizeof up);
	slurp("/proc/loadavg", load, sizeof load);
	upsecs = atol(up);
	localtime_r(&now, &tm);
	for (i = 0; i < nprocs; i++) {
		procs[i].cpu = secs > 0 ? (procs[i].ticks - procs[i].prev) * 100.0 / hz / secs : 0;
		run += procs[i].state == 'R';
		slp += procs[i].state == 'S' || procs[i].state == 'I' || procs[i].state == 'D';
	}
	qsort(procs, nprocs, sizeof *procs, cmp);
	slurp("/proc/meminfo", buf, sizeof buf);
	total = field(buf, "MemTotal:");
	freem = field(buf, "MemFree:");
	avail = field(buf, "MemAvailable:");
	buffers = field(buf, "Buffers:");
	cached = field(buf, "Cached:") + field(buf, "SReclaimable:");
	if (!batch)
		printf("\033[H\033[2J");
	{
		char *sp = load;
		for (i = 0; i < 3 && sp && *sp; i++)
			sp = strchr(sp + 1, ' ');
		if (sp)
			*sp = 0;
	}
	printf("top - %02d:%02d:%02d up %ld:%02ld, load average: %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, upsecs / 3600,
	       upsecs % 3600 / 60, load);
	printf("Tasks: %d total, %d running, %d sleeping\n", nprocs, run, slp);
	printf("%%Cpu(s): %5.1f us+sy, %5.1f id\n", dt ? (dt - didle) * 100.0 / dt : 0.0, dt ? didle * 100.0 / dt : 100.0);
	printf("MiB Mem: %8.1f total, %8.1f free, %8.1f used, %8.1f buff/cache, %8.1f avail\n\n", total / 1024.0, freem / 1024.0,
	       (total - freem - buffers - cached) / 1024.0, (buffers + cached) / 1024.0, avail / 1024.0);
	printf("\033[7m%7s %-8s %3s %3s %8s %8s S %5s %5s %9s %s\033[0m\n", "PID", "USER", "PR", "NI", "VIRT", "RES", "%CPU",
	       "%MEM", "TIME+", "COMMAND");
	shown = batch ? nprocs : rows - 8;
	for (i = 0; i < nprocs && i < shown; i++) {
		struct proc *p = &procs[i];
		struct passwd *pw = getpwuid((uid_t)p->uid);
		unsigned long long t = p->ticks * 100 / hz;
		snprintf(user, sizeof user, "%s", pw ? pw->pw_name : "?");
		printf("%7d %-8.8s %3d %3d %8llu %8llu %c %5.1f %5.1f %3llu:%02llu.%02llu %.*s\n", p->pid, user, p->prio, p->nice,
		       p->vsize, p->rss, p->state, p->cpu, total ? p->rss * 100.0 / total : 0, t / 6000, t / 100 % 60, t % 100,
		       batch ? 64 : cols > 80 ? cols - 70 : 10, p->comm);
	}
	fflush(stdout);
}

int main(int argc, char **argv)
{
	double delay = 2;
	long iterations = -1, k;
	int c, batch = !isatty(1), tty_mode = 0;
	struct termios saved, t;
	struct winsize ws;
	struct timespec a, b;
	unsigned long long t0, t1, i0 = 0, i1 = 0;
	while ((c = getopt(argc, argv, "bd:n:")) != -1)
		switch (c) {
		case 'b': batch = 1; break;
		case 'd': delay = atof(optarg); break;
		case 'n': iterations = atol(optarg); break;
		default:
			fprintf(stderr, "usage: top [-b] [-d SECONDS] [-n COUNT]\n");
			return 1;
		}
	if (delay < 0.1)
		delay = 0.1;
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 10) {
		rows = ws.ws_row;
		cols = ws.ws_col;
	}
	if (!batch && isatty(0) && tcgetattr(0, &saved) == 0) {
		t = saved;
		t.c_lflag &= ~(ICANON | ECHO);
		tcsetattr(0, TCSANOW, &t);
		tty_mode = 1;
	}
	scan();
	t0 = cpu_total(&i0);
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (k = 0; iterations < 0 || k < iterations; k++) {
		struct pollfd p = { 0, POLLIN, 0 };
		int wait_ms = k ? (int)(delay * 1000) : 200;
		if (tty_mode && poll(&p, 1, wait_ms) > 0) {
			char ch;
			if (read(0, &ch, 1) == 1) {
				if (ch == 'q')
					break;
				if (ch == 'M')
					sort_mem = 1;
				if (ch == 'P')
					sort_mem = 0;
			}
		} else if (!tty_mode) {
			struct timespec ts = { wait_ms / 1000, wait_ms % 1000 * 1000000L };
			nanosleep(&ts, NULL);
		}
		scan();
		i1 = 0;
		t1 = cpu_total(&i1);
		clock_gettime(CLOCK_MONOTONIC, &b);
		show((b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9, t1 - t0, i1 - i0, batch);
		if (batch)
			putchar('\n');
		a = b;
		t0 = t1;
		i0 = i1;
	}
	if (tty_mode) {
		tcsetattr(0, TCSANOW, &saved);
		printf("\n");
	}
	return 0;
}
