#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/wait.h>

#define CLONE_NEWNS     0x00020000
#define CLONE_NEWCGROUP 0x02000000
#define CLONE_NEWUTS    0x04000000
#define CLONE_NEWIPC    0x08000000
#define CLONE_NEWUSER   0x10000000
#define CLONE_NEWPID    0x20000000
#define CLONE_NEWNET    0x40000000
#define CLONE_NEWTIME   0x00000080

static int write_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC), ok;
	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	close(fd);
	return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
	int flags = 0, i, fork_child = 0, map_root = 0, mount_proc = 0, st;
	uid_t uid = getuid();
	gid_t gid = getgid();
	char *sh[] = { getenv("SHELL") ? getenv("SHELL") : "/bin/sh", NULL };
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "--")) {
			i++;
			break;
		}
		if (!strcmp(a, "--mount-proc")) {
			mount_proc = 1;
			flags |= CLONE_NEWNS;
			continue;
		}
		if (!strcmp(a, "--fork")) {
			fork_child = 1;
			continue;
		}
		if (!strcmp(a, "--map-root-user")) {
			map_root = 1;
			flags |= CLONE_NEWUSER;
			continue;
		}
		if (a[1] == '-')
			goto usage;
		for (a++; *a; a++)
			switch (*a) {
			case 'm': flags |= CLONE_NEWNS; break;
			case 'u': flags |= CLONE_NEWUTS; break;
			case 'i': flags |= CLONE_NEWIPC; break;
			case 'n': flags |= CLONE_NEWNET; break;
			case 'p': flags |= CLONE_NEWPID; break;
			case 'U': flags |= CLONE_NEWUSER; break;
			case 'C': flags |= CLONE_NEWCGROUP; break;
			case 'T': flags |= CLONE_NEWTIME; break;
			case 'f': fork_child = 1; break;
			case 'r': map_root = 1; flags |= CLONE_NEWUSER; break;
			default: goto usage;
			}
	}
	if (!flags)
		goto usage;
	if (unshare(flags) < 0) {
		fprintf(stderr, "unshare: unshare failed: %s\n", strerror(errno));
		return 1;
	}
	if (map_root) {
		char map[64];
		write_file("/proc/self/setgroups", "deny");
		snprintf(map, sizeof map, "0 %u 1", (unsigned)uid);
		if (write_file("/proc/self/uid_map", map) < 0) {
			fprintf(stderr, "unshare: cannot write uid_map: %s\n", strerror(errno));
			return 1;
		}
		snprintf(map, sizeof map, "0 %u 1", (unsigned)gid);
		if (write_file("/proc/self/gid_map", map) < 0) {
			fprintf(stderr, "unshare: cannot write gid_map: %s\n", strerror(errno));
			return 1;
		}
	}
	if (fork_child || (flags & CLONE_NEWPID)) {
		pid_t pid = fork();
		if (pid < 0) {
			perror("unshare: fork");
			return 1;
		}
		if (pid) {
			signal(SIGINT, SIG_IGN);
			signal(SIGTERM, SIG_IGN);
			while (waitpid(pid, &st, 0) < 0)
				if (errno != EINTR)
					return 1;
			return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
		}
	}
	if (flags & CLONE_NEWNS)
		mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL);
	if (mount_proc && (mount("none", "/proc", NULL, MS_REC | MS_PRIVATE, NULL), mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) < 0) {
		fprintf(stderr, "unshare: mount /proc failed: %s\n", strerror(errno));
		return 1;
	}
	if (i < argc)
		execvp(argv[i], argv + i);
	else
		execvp(sh[0], sh);
	fprintf(stderr, "unshare: %s: %s\n", i < argc ? argv[i] : sh[0], strerror(errno));
	return errno == ENOENT ? 127 : 126;
usage:
	fprintf(stderr, "usage: unshare [-muinpUCTfr] [--mount-proc] [--fork] [--map-root-user] [COMMAND [ARG]...]\n");
	return 1;
}
