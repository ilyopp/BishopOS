#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/utsname.h>
#include "bsh.h"

int interactive;
volatile int sigint;

static int in_fd;
static char rbuf[LINE_MAX];
static size_t rpos, rlen;

static int read_line(char *line, size_t cap)
{
	size_t n = 0;
	ssize_t r;
	int truncated = 0;
	char c;

	for (;;) {
		if (rpos == rlen) {
			r = read(in_fd, rbuf, sizeof rbuf);
			if (r < 0 && errno == EINTR)
				return -1;
			if (r <= 0) {
				if (n == 0)
					return 0;
				break;
			}
			rpos = 0;
			rlen = r;
		}
		c = rbuf[rpos++];
		if (c == '\n')
			break;
		if (n + 1 < cap)
			line[n++] = c;
		else
			truncated = 1;
	}
	line[n] = 0;
	if (truncated) {
		dprintf(2, "bsh: line too long\n");
		return -1;
	}
	return 1;
}

static void make_prompt(char *buf, size_t size)
{
	struct utsname u;
	char cwd[4096];
	if (uname(&u) < 0)
		strcpy(u.nodename, "bishop");
	if (!getcwd(cwd, sizeof cwd))
		strcpy(cwd, "?");
	snprintf(buf, size, "%s:%s# ", u.nodename, cwd);
}

static void on_signal(int sig)
{
	if (sig == SIGINT)
		sigint = 1;
}

int main(int argc, char **argv)
{
	static char line[LINE_MAX];
	char prompt[256];
	struct sigaction sa = { on_signal, 0, 0 };
	int r;

	var_init(environ);
	if (!var_get("PATH", 4))
		var_set("PATH", 4, "/bin", 1);
	if (argc > 1 && !strcmp(argv[1], "-c")) {
		if (argc < 3) {
			dprintf(2, "usage: bsh [-c COMMAND | FILE]\n");
			return 2;
		}
		return run_line(argv[2]);
	}
	if (argc > 1) {
		in_fd = open(argv[1], O_RDONLY | O_CLOEXEC);
		if (in_fd < 0) {
			dprintf(2, "bsh: %s: %s\n", argv[1], strerror(errno));
			return 127;
		}
	}
	interactive = argc == 1 && isatty(0);
	if (interactive) {
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGQUIT, &sa, NULL);
	}
	for (;;) {
		if (interactive) {
			job_reap();
			make_prompt(prompt, sizeof prompt);
			r = edit_line(prompt, line, sizeof line);
			if (r == -3) {
				dprintf(2, "%s", prompt);
				r = read_line(line, sizeof line);
			}
			if (r > 0)
				history_add(line);
		} else {
			r = read_line(line, sizeof line);
		}
		if (r == 0)
			break;
		if (r > 0)
			run_line(line);
	}
	return status;
}
