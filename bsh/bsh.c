#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <sys/wait.h>

#define LINE_MAX 4096
#define TOK_MAX  256
#define ARG_MAX  64
#define CMD_MAX  16

enum { T_WORD, T_PIPE, T_IN, T_OUT, T_APPEND };

struct tok {
	int type;
	char *s;
};

struct cmd {
	char *argv[ARG_MAX + 1];
	int argc;
	char *in;
	char *out;
	int append;
};

static int status;
static int interactive;
static int in_fd;
static char rbuf[LINE_MAX];
static size_t rpos, rlen;
static char wbuf[LINE_MAX * 2];

static int syntax(const char *msg)
{
	dprintf(2, "bsh: syntax error: %s\n", msg);
	return -1;
}

static int readline(char *line, size_t cap)
{
	size_t n = 0;
	char c;
	for (;;) {
		if (rpos == rlen) {
			ssize_t r = read(in_fd, rbuf, sizeof rbuf);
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
	}
	line[n] = 0;
	return 1;
}

static char *put_status(char *w)
{
	char num[12];
	int n = snprintf(num, sizeof num, "%d", status);
	memcpy(w, num, n);
	return w + n;
}

static int tokenize(const char *p, struct tok *t, int max)
{
	char *w = wbuf;
	int n = 0;

	for (;;) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p || *p == '#')
			return n;
		if (n == max)
			return syntax("too many words");
		t[n].s = NULL;
		if (*p == '|') {
			t[n++].type = T_PIPE;
			p++;
			continue;
		}
		if (*p == '<') {
			t[n++].type = T_IN;
			p++;
			continue;
		}
		if (*p == '>') {
			t[n++].type = p[1] == '>' ? T_APPEND : T_OUT;
			p += p[1] == '>' ? 2 : 1;
			continue;
		}
		t[n].type = T_WORD;
		t[n].s = w;
		while (*p && !strchr(" \t|<>", *p)) {
			if (*p == '\'') {
				for (p++; *p && *p != '\''; p++)
					*w++ = *p;
				if (!*p)
					return syntax("unterminated quote");
				p++;
			} else if (*p == '"') {
				for (p++; *p && *p != '"'; p++) {
					if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$'))
						*w++ = *++p;
					else if (*p == '$' && p[1] == '?')
						w = put_status(w), p++;
					else
						*w++ = *p;
				}
				if (!*p)
					return syntax("unterminated quote");
				p++;
			} else if (*p == '\\' && p[1]) {
				*w++ = p[1];
				p += 2;
			} else if (*p == '$' && p[1] == '?') {
				w = put_status(w);
				p += 2;
			} else {
				*w++ = *p++;
			}
		}
		*w++ = 0;
		n++;
	}
}

static int parse(struct tok *t, int nt, struct cmd *c, int max)
{
	int n = 0, i;
	struct cmd *cur;

	if (nt == 0)
		return 0;
	memset(&c[0], 0, sizeof c[0]);
	for (i = 0; i < nt; i++) {
		cur = &c[n];
		if (t[i].type == T_WORD) {
			if (cur->argc == ARG_MAX)
				return syntax("too many arguments");
			cur->argv[cur->argc++] = t[i].s;
		} else if (t[i].type == T_PIPE) {
			if (!cur->argc)
				return syntax("unexpected |");
			if (++n == max)
				return syntax("pipeline too long");
			memset(&c[n], 0, sizeof c[n]);
		} else {
			if (i + 1 == nt || t[i + 1].type != T_WORD)
				return syntax("missing file name");
			if (t[i].type == T_IN) {
				cur->in = t[i + 1].s;
			} else {
				cur->out = t[i + 1].s;
				cur->append = t[i].type == T_APPEND;
			}
			i++;
		}
	}
	if (!c[n].argc)
		return syntax("missing command");
	return n + 1;
}

static int move_fd(int fd, int target)
{
	if (fd != target) {
		if (dup2(fd, target) < 0)
			return -1;
		close(fd);
	}
	return 0;
}

static int redirect(struct cmd *c)
{
	int fd;
	if (c->in) {
		fd = open(c->in, O_RDONLY);
		if (fd < 0 || move_fd(fd, 0) < 0) {
			dprintf(2, "bsh: %s: %s\n", c->in, strerror(errno));
			return -1;
		}
	}
	if (c->out) {
		fd = open(c->out, O_WRONLY | O_CREAT | (c->append ? O_APPEND : O_TRUNC), 0644);
		if (fd < 0 || move_fd(fd, 1) < 0) {
			dprintf(2, "bsh: %s: %s\n", c->out, strerror(errno));
			return -1;
		}
	}
	return 0;
}

static int is_builtin(const char *name)
{
	return !strcmp(name, "cd") || !strcmp(name, "pwd") || !strcmp(name, "exit");
}

static int builtin(struct cmd *c)
{
	char buf[4096];
	const char *dir;

	if (!strcmp(c->argv[0], "cd")) {
		dir = c->argc > 1 ? c->argv[1] : getenv("HOME");
		if (!dir)
			dir = "/";
		if (chdir(dir) < 0) {
			dprintf(2, "bsh: cd: %s: %s\n", dir, strerror(errno));
			return 1;
		}
		return 0;
	}
	if (!strcmp(c->argv[0], "pwd")) {
		if (!getcwd(buf, sizeof buf)) {
			dprintf(2, "bsh: pwd: %s\n", strerror(errno));
			return 1;
		}
		printf("%s\n", buf);
		return 0;
	}
	exit(c->argc > 1 ? atoi(c->argv[1]) : status);
}

static void execute(char **argv)
{
	char path[4096];
	const char *p, *end;
	size_t len, nlen = strlen(argv[0]);
	int err = ENOENT;

	if (strchr(argv[0], '/')) {
		execve(argv[0], argv, environ);
		err = errno;
	} else {
		p = getenv("PATH");
		if (!p)
			p = "/bin";
		for (;;) {
			end = strchr(p, ':');
			len = end ? (size_t)(end - p) : strlen(p);
			if (len == 0) {
				p = ".";
				len = 1;
			}
			if (len + nlen + 2 <= sizeof path) {
				memcpy(path, p, len);
				path[len] = '/';
				strcpy(path + len + 1, argv[0]);
				execve(path, argv, environ);
				if (errno != ENOENT && errno != ENOTDIR)
					err = errno;
			}
			if (!end)
				break;
			p = end + 1;
		}
	}
	if (err == ENOENT) {
		dprintf(2, "bsh: %s: command not found\n", argv[0]);
		_exit(127);
	}
	dprintf(2, "bsh: %s: %s\n", argv[0], strerror(err));
	_exit(126);
}

static void run_builtin(struct cmd *c)
{
	int in = dup(0), out = dup(1);
	if (in < 0 || out < 0) {
		dprintf(2, "bsh: dup: %s\n", strerror(errno));
		if (in >= 0)
			close(in);
		if (out >= 0)
			close(out);
		status = 1;
		return;
	}
	status = redirect(c) < 0 ? 1 : builtin(c);
	dup2(in, 0);
	dup2(out, 1);
	close(in);
	close(out);
}

static void run(struct cmd *c, int n)
{
	pid_t pids[CMD_MAX], pid;
	int prev = -1, p[2], i, j, st = 0;

	if (n == 1 && is_builtin(c[0].argv[0])) {
		run_builtin(&c[0]);
		return;
	}
	for (i = 0; i < n; i++) {
		if (i < n - 1 && pipe(p) < 0) {
			dprintf(2, "bsh: pipe: %s\n", strerror(errno));
			break;
		}
		pid = fork();
		if (pid < 0) {
			dprintf(2, "bsh: fork: %s\n", strerror(errno));
			if (i < n - 1) {
				close(p[0]);
				close(p[1]);
			}
			break;
		}
		if (pid == 0) {
			if (prev >= 0)
				move_fd(prev, 0);
			if (i < n - 1) {
				close(p[0]);
				move_fd(p[1], 1);
			}
			if (redirect(&c[i]) < 0)
				_exit(1);
			if (is_builtin(c[i].argv[0]))
				_exit(builtin(&c[i]));
			execute(c[i].argv);
		}
		pids[i] = pid;
		if (prev >= 0)
			close(prev);
		prev = -1;
		if (i < n - 1) {
			close(p[1]);
			prev = p[0];
		}
	}
	if (prev >= 0)
		close(prev);
	for (j = 0; j < i; j++)
		while (waitpid(pids[j], &st, 0) < 0 && errno == EINTR)
			;
	if (i < n)
		status = 1;
	else if (WIFSIGNALED(st))
		status = 128 + WTERMSIG(st);
	else
		status = WEXITSTATUS(st);
	if (interactive && WIFSIGNALED(st) && WTERMSIG(st) == SIGINT)
		write(2, "\n", 1);
}

static void run_line(const char *line)
{
	struct tok t[TOK_MAX];
	struct cmd c[CMD_MAX];
	int nt, n;

	nt = tokenize(line, t, TOK_MAX);
	if (nt < 0) {
		status = 2;
		return;
	}
	n = parse(t, nt, c, CMD_MAX);
	if (n < 0) {
		status = 2;
		return;
	}
	if (n)
		run(c, n);
}

static void prompt(void)
{
	struct utsname u;
	char cwd[4096];
	if (uname(&u) < 0)
		strcpy(u.nodename, "bishop");
	if (!getcwd(cwd, sizeof cwd))
		strcpy(cwd, "?");
	dprintf(2, "%s:%s# ", u.nodename, cwd);
}

static void on_signal(int sig)
{
	(void)sig;
}

int main(int argc, char **argv)
{
	static char line[LINE_MAX];
	struct sigaction sa = { on_signal, 0, 0 };
	int r;

	if (argc > 1 && !strcmp(argv[1], "-c")) {
		if (argc < 3) {
			dprintf(2, "usage: bsh [-c COMMAND | FILE]\n");
			return 2;
		}
		run_line(argv[2]);
		return status;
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
		if (interactive)
			prompt();
		r = readline(line, sizeof line);
		if (r == 0)
			break;
		if (r < 0) {
			write(2, "\n", 1);
			continue;
		}
		run_line(line);
	}
	return status;
}
