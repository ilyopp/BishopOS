#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int signum(const char *s)
{
	static const struct {
		const char *name;
		int num;
	} names[] = { { "HUP", 1 },   { "INT", 2 },	{ "QUIT", 3 },	{ "KILL", 9 },	{ "USR1", 10 }, { "SEGV", 11 },
		      { "USR2", 12 }, { "PIPE", 13 }, { "ALRM", 14 }, { "TERM", 15 }, { "CONT", 18 }, { "STOP", 19 },
		      { "TSTP", 20 } };
	size_t i;
	if (!strncmp(s, "SIG", 3))
		s += 3;
	if (isdigit((unsigned char)*s))
		return atoi(s);
	for (i = 0; i < sizeof names / sizeof *names; i++)
		if (!strcmp(s, names[i].name))
			return names[i].num;
	return -1;
}

static int readfile(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return (int)n;
}

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int kill_mode = !strcmp(me, "pkill") || !strcmp(me, "killall"), killall = !strcmp(me, "killall");
	int pidof = !strcmp(me, "pidof");
	int c, sig = SIGTERM, full = 0, exact = killall || pidof, list = 0, count = 0, newest = 0, oldest = 0, found = 0, i;
	int quiet = 0;
	long uid = -1, best_start = -1, best_pid = -1;
	const char *delim = pidof ? " " : "\n";
	struct regex *re = NULL;
	DIR *d;
	struct dirent *e;
	pid_t self = getpid();
	if (kill_mode && argc > 1 && argv[1][0] == '-' && (isdigit((unsigned char)argv[1][1]) || isupper((unsigned char)argv[1][1]))) {
		if ((sig = signum(argv[1] + 1)) <= 0) {
			fprintf(stderr, "%s: unknown signal %s\n", me, argv[1] + 1);
			return 2;
		}
		argv[1] = argv[0];
		argv++;
		argc--;
	}
	while (!pidof && (c = getopt(argc, argv, "fxlcnoqd:u:s:")) != -1)
		switch (c) {
		case 'f': full = 1; break;
		case 'x': exact = 1; break;
		case 'l': list = 1; break;
		case 'c': count = 1; break;
		case 'n': newest = 1; break;
		case 'o': oldest = 1; break;
		case 'q': quiet = 1; break;
		case 'd': delim = optarg; break;
		case 's':
			if ((sig = signum(optarg)) <= 0)
				goto usage;
			break;
		case 'u': {
			struct passwd *p = getpwnam(optarg);
			char *end;
			uid = p ? (long)p->pw_uid : strtol(optarg, &end, 10);
			if (!p && *end)
				goto usage;
			break;
		}
		default: goto usage;
		}
	if (pidof)
		optind = 1;
	if (optind >= argc && uid < 0)
		goto usage;
	for (i = optind; i < argc || (i == optind && optind >= argc); i++) {
		if (i < argc && !exact && !(re = rx_compile(argv[i], RX_EXTENDED))) {
			fprintf(stderr, "%s: bad pattern %s\n", me, argv[i]);
			return 2;
		}
		if (!(d = opendir("/proc"))) {
			perror("/proc");
			return 3;
		}
		while ((e = readdir(d))) {
			char path[300], comm[256] = "", cmd[4096] = "", line[4096];
			struct stat st;
			int n, k;
			long pid = strtol(e->d_name, NULL, 10), start = 0;
			const char *subject;
			if (pid <= 0 || pid == self)
				continue;
			snprintf(path, sizeof path, "/proc/%ld", pid);
			if (stat(path, &st) < 0 || (uid >= 0 && (long)st.st_uid != uid))
				continue;
			snprintf(path, sizeof path, "/proc/%ld/comm", pid);
			if (readfile(path, comm, sizeof comm) < 0)
				continue;
			comm[strcspn(comm, "\n")] = 0;
			snprintf(path, sizeof path, "/proc/%ld/cmdline", pid);
			n = readfile(path, cmd, sizeof cmd);
			for (k = 0; k < n - 1; k++)
				if (!cmd[k])
					cmd[k] = ' ';
			if (n <= 0)
				snprintf(cmd, sizeof cmd, "[%s]", comm);
			if (pidof || killall) {
				char *base = cmd, *sp = strchr(cmd, ' ');
				char first[4096];
				snprintf(first, sizeof first, "%.*s", sp ? (int)(sp - cmd) : (int)strlen(cmd), cmd);
				base = strrchr(first, '/') ? strrchr(first, '/') + 1 : first;
				if (i < argc && strcmp(comm, argv[i]) && strcmp(base, argv[i]) && strcmp(first, argv[i]))
					continue;
			} else if (i < argc) {
				subject = full ? cmd : comm;
				if (exact ? strcmp(subject, argv[i]) : !rx_exec(re, subject))
					continue;
			}
			snprintf(path, sizeof path, "/proc/%ld/stat", pid);
			if (readfile(path, line, sizeof line) > 0) {
				char *p = strrchr(line, ')');
				for (k = 0; p && k < 20; k++)
					p = strchr(p + 1, ' ');
				start = p ? strtol(p + 1, NULL, 10) : 0;
			}
			if (newest || oldest) {
				if (best_pid < 0 || (newest ? start >= best_start : start < best_start)) {
					best_pid = pid;
					best_start = start;
				}
				continue;
			}
			if (kill_mode) {
				if (kill((pid_t)pid, sig) < 0) {
					if (!quiet)
						fprintf(stderr, "%s: %ld: %s\n", me, pid, strerror(errno));
					continue;
				}
			} else if (!count) {
				printf("%s%ld", found ? delim : "", pid);
				if (list)
					printf(" %s", full ? cmd : comm);
			}
			found++;
		}
		closedir(d);
		if (re) {
			rx_free(re);
			re = NULL;
		}
	}
	if (best_pid >= 0) {
		if (kill_mode)
			found = kill((pid_t)best_pid, sig) == 0;
		else if (!count) {
			printf("%ld\n", best_pid);
			found = 1;
		} else
			found = 1;
	} else if (found && !kill_mode && !count)
		putchar('\n');
	if (count)
		printf("%d\n", found);
	if (!found && killall && !quiet)
		for (i = optind; i < argc; i++)
			fprintf(stderr, "%s: no process found\n", argv[i]);
	return found ? 0 : 1;
usage:
	fprintf(stderr, "usage: %s [-f] [-x] [-l] [-c] [-n|-o] [-u USER] [-SIGNAL|-s SIGNAL] PATTERN\n", me);
	return 2;
}
