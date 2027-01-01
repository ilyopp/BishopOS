#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

int main(int argc, char **argv)
{
	int i = 1, which = PRIO_PROCESS, prio, status = 0;
	char *end;
	if (i < argc && !strcmp(argv[i], "-n"))
		i++;
	if (i >= argc)
		goto usage;
	prio = (int)strtol(argv[i++], &end, 10);
	if (*end)
		goto usage;
	for (; i < argc; i++) {
		long who;
		int old;
		if (!strcmp(argv[i], "-p")) {
			which = PRIO_PROCESS;
			continue;
		}
		if (!strcmp(argv[i], "-g")) {
			which = PRIO_PGRP;
			continue;
		}
		if (!strcmp(argv[i], "-u")) {
			which = PRIO_USER;
			continue;
		}
		who = strtol(argv[i], &end, 10);
		if (*end) {
			struct passwd *p = which == PRIO_USER ? getpwnam(argv[i]) : NULL;
			if (!p) {
				fprintf(stderr, "renice: %s: unknown\n", argv[i]);
				status = 1;
				continue;
			}
			who = p->pw_uid;
		}
		errno = 0;
		old = getpriority(which, (id_t)who);
		if ((old == -1 && errno) || setpriority(which, (id_t)who, prio) < 0) {
			fprintf(stderr, "renice: %s: %s\n", argv[i], strerror(errno));
			status = 1;
			continue;
		}
		printf("%s (%s ID) old priority %d, new priority %d\n", argv[i],
		       which == PRIO_USER ? "user" : which == PRIO_PGRP ? "process group" : "process", old, prio);
	}
	return status;
usage:
	fprintf(stderr, "usage: renice [-n] PRIORITY [-p|-g|-u] ID...\n");
	return 1;
}
