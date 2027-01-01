#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>

static const struct {
	const char *opt, *name, *desc, *unit;
} res[RLIM_NLIMITS] = {
	{ "cpu", "CPU", "CPU time", "seconds" },
	{ "fsize", "FSIZE", "max file size", "bytes" },
	{ "data", "DATA", "max data size", "bytes" },
	{ "stack", "STACK", "max stack size", "bytes" },
	{ "core", "CORE", "max core file size", "bytes" },
	{ "rss", "RSS", "max resident set size", "bytes" },
	{ "nproc", "NPROC", "max number of processes", "processes" },
	{ "nofile", "NOFILE", "max number of open files", "files" },
	{ "memlock", "MEMLOCK", "max locked-in-memory address space", "bytes" },
	{ "as", "AS", "address space limit", "bytes" },
	{ "locks", "LOCKS", "max number of file locks held", "locks" },
	{ "sigpending", "SIGPENDING", "max number of pending signals", "signals" },
	{ "msgqueue", "MSGQUEUE", "max bytes in POSIX mqueues", "bytes" },
	{ "nice", "NICE", "max nice prio allowed to raise", "" },
	{ "rtprio", "RTPRIO", "max real-time priority", "" },
	{ "rttime", "RTTIME", "timeout for real-time tasks", "microsecs" },
};

static int parse_value(const char *s, rlim_t *v)
{
	char *end;
	if (!strcmp(s, "unlimited") || !strcmp(s, "infinity")) {
		*v = RLIM_INFINITY;
		return 0;
	}
	*v = strtoul(s, &end, 10);
	return *end || end == s ? -1 : 0;
}

static void value(rlim_t v)
{
	if (v == RLIM_INFINITY)
		printf(" %9s", "unlimited");
	else
		printf(" %9lu", v);
}

int main(int argc, char **argv)
{
	pid_t pid = 0;
	int i, k, nset = 0, show[RLIM_NLIMITS] = { 0 }, nshow = 0, noheadings = 0;
	struct {
		int res;
		char *spec;
	} set[RLIM_NLIMITS];
	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		char *a = argv[i] + (argv[i][1] == '-' ? 2 : 1), *eq = strchr(a, '=');
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(a, "p") || !strcmp(a, "pid")) {
			if (++i >= argc)
				goto usage;
			pid = (pid_t)atoi(argv[i]);
			continue;
		}
		if (!strncmp(a, "pid=", 4)) {
			pid = (pid_t)atoi(a + 4);
			continue;
		}
		if (!strcmp(a, "noheadings")) {
			noheadings = 1;
			continue;
		}
		if (eq)
			*eq = 0;
		for (k = 0; k < RLIM_NLIMITS; k++)
			if (!strcmp(a, res[k].opt))
				break;
		if (k == RLIM_NLIMITS)
			goto usage;
		if (eq) {
			set[nset].res = k;
			set[nset++].spec = eq + 1;
		} else {
			show[k] = 1;
			nshow++;
		}
	}
	for (k = 0; k < nset; k++) {
		struct rlimit rl;
		char *colon = strchr(set[k].spec, ':');
		prlimit(pid, set[k].res, NULL, &rl);
		if (colon) {
			*colon = 0;
			if ((*set[k].spec && parse_value(set[k].spec, &rl.rlim_cur)) || (colon[1] && parse_value(colon + 1, &rl.rlim_max)))
				goto usage;
		} else {
			if (parse_value(set[k].spec, &rl.rlim_cur))
				goto usage;
			rl.rlim_max = rl.rlim_cur;
		}
		if (prlimit(pid, set[k].res, &rl, NULL) < 0) {
			fprintf(stderr, "prlimit: failed to set the %s resource limit: %s\n", res[set[k].res].name, strerror(errno));
			return 1;
		}
	}
	if (i < argc) {
		execvp(argv[i], argv + i);
		fprintf(stderr, "prlimit: %s: %s\n", argv[i], strerror(errno));
		return errno == ENOENT ? 127 : 126;
	}
	if (nset && !nshow)
		return 0;
	if (!noheadings)
		printf("%-10s %-34s %9s %9s %s\n", "RESOURCE", "DESCRIPTION", "SOFT", "HARD", "UNITS");
	for (i = 0; i < RLIM_NLIMITS; i++) {
		struct rlimit rl;
		int j, rank;
		for (k = 0; k < RLIM_NLIMITS; k++) {
			for (rank = 0, j = 0; j < RLIM_NLIMITS; j++)
				rank += strcmp(res[j].name, res[k].name) < 0;
			if (rank == i)
				break;
		}
		if (nshow && !show[k])
			continue;
		if (prlimit(pid, k, NULL, &rl) < 0) {
			fprintf(stderr, "prlimit: failed to get the %s resource limit: %s\n", res[k].name, strerror(errno));
			return 1;
		}
		printf("%-10s %-34s", res[k].name, res[k].desc);
		value(rl.rlim_cur);
		value(rl.rlim_max);
		printf(" %s\n", res[k].unit);
	}
	return 0;
usage:
	fprintf(stderr, "usage: prlimit [-p PID] [--RESOURCE[=SOFT[:HARD]]]... [COMMAND [ARG]...]\n");
	return 1;
}
