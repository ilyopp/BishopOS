#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "bsh.h"

#define TOK_MAX 512
#define JOB_MAX 64

enum { T_WORD, T_PIPE, T_AND, T_OR, T_SEMI, T_BG, T_REDIR };
enum { R_IN, R_OUT, R_APPEND, R_DUP };

struct tok {
	int type;
	int fd;
	int rtype;
	char *s;
};

struct redir {
	int fd;
	int type;
	char *word;
};

struct cmd {
	char *words[ARG_MAX];
	int nwords;
	struct redir r[REDIR_MAX];
	int nr;
};

struct pipeline {
	int first;
	int n;
	int next;
};

struct builtin {
	const char *name;
	int (*fn)(int, char **);
};

int status;
pid_t last_bg;

static char rawbuf[LINE_MAX * 2];
static struct tok toks[TOK_MAX];
static struct cmd cmds[CMD_MAX];
static struct pipeline pipes[CMD_MAX];
static pid_t jobs[JOB_MAX];
static int njobs;

static int decode(int st)
{
	return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : WEXITSTATUS(st);
}

static int b_cd(int argc, char **argv)
{
	char cwd[4096];
	const char *dir = argc > 1 ? argv[1] : var_get("HOME", 4);
	if (!dir || !*dir)
		dir = "/";
	if (chdir(dir) < 0) {
		dprintf(2, "bsh: cd: %s: %s\n", dir, strerror(errno));
		return 1;
	}
	if (getcwd(cwd, sizeof cwd))
		var_set("PWD", 3, cwd, 1);
	return 0;
}

static int b_pwd(int argc, char **argv)
{
	char cwd[4096];
	(void)argc;
	(void)argv;
	if (!getcwd(cwd, sizeof cwd)) {
		dprintf(2, "bsh: pwd: %s\n", strerror(errno));
		return 1;
	}
	printf("%s\n", cwd);
	return 0;
}

static int b_exit(int argc, char **argv)
{
	exit(argc > 1 ? atoi(argv[1]) : status);
}

static int b_export(int argc, char **argv)
{
	int i, n, ret = 0, r;
	if (argc == 1) {
		var_list(1);
		return 0;
	}
	for (i = 1; i < argc; i++) {
		n = var_name_len(argv[i]);
		if (!n || (argv[i][n] && argv[i][n] != '=')) {
			dprintf(2, "bsh: export: %s: invalid name\n", argv[i]);
			ret = 1;
			continue;
		}
		if (argv[i][n] == '=')
			r = var_set(argv[i], n, argv[i] + n + 1, 1);
		else
			r = var_export(argv[i], n);
		if (r < 0) {
			dprintf(2, "bsh: export: %s: no space left\n", argv[i]);
			ret = 1;
		}
	}
	return ret;
}

static int b_unset(int argc, char **argv)
{
	int i, n, ret = 0;
	for (i = 1; i < argc; i++) {
		n = var_name_len(argv[i]);
		if (!n || argv[i][n]) {
			dprintf(2, "bsh: unset: %s: invalid name\n", argv[i]);
			ret = 1;
			continue;
		}
		var_unset(argv[i], n);
	}
	return ret;
}

static int b_set(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	var_list(0);
	return 0;
}

static int b_true(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return 0;
}

static int b_false(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return 1;
}

static int b_wait(int argc, char **argv)
{
	int st, ret = 0;
	(void)argc;
	(void)argv;
	while (njobs > 0) {
		if (waitpid(jobs[njobs - 1], &st, 0) < 0) {
			if (errno == EINTR)
				return 130;
		} else {
			ret = decode(st);
		}
		njobs--;
	}
	return ret;
}

static const struct builtin builtins[] = {
	{ "cd", b_cd },
	{ "exit", b_exit },
	{ "export", b_export },
	{ "false", b_false },
	{ "pwd", b_pwd },
	{ "set", b_set },
	{ "true", b_true },
	{ "unset", b_unset },
	{ "wait", b_wait },
};

#define NBUILTINS (int)(sizeof builtins / sizeof *builtins)

const char *builtin_name(int i)
{
	return i < NBUILTINS ? builtins[i].name : NULL;
}

static const struct builtin *find_builtin(const char *name)
{
	int i;
	for (i = 0; i < NBUILTINS; i++)
		if (!strcmp(builtins[i].name, name))
			return &builtins[i];
	return NULL;
}

static int syntax(const char *msg)
{
	dprintf(2, "bsh: syntax error: %s\n", msg);
	return -1;
}

static int unexpected(int type)
{
	static const char *const names[] = { "word", "|", "&&", "||", ";", "&", "redirection" };
	dprintf(2, "bsh: syntax error: unexpected '%s'\n", names[type]);
	return -1;
}

static int lex(const char *p)
{
	char *w = rawbuf, q;
	struct tok *k;
	int n = 0;

	for (;;) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p || *p == '#')
			return n;
		if (n == TOK_MAX)
			return syntax("too many words");
		k = &toks[n++];
		k->s = NULL;
		k->fd = -1;
		if (*p == '|' || *p == '&') {
			if (p[1] == *p) {
				k->type = *p == '|' ? T_OR : T_AND;
				p += 2;
			} else {
				k->type = *p == '|' ? T_PIPE : T_BG;
				p++;
			}
			continue;
		}
		if (*p == ';') {
			k->type = T_SEMI;
			p++;
			continue;
		}
		if (*p == '<' || *p == '>' || (*p >= '0' && *p <= '9' && (p[1] == '<' || p[1] == '>'))) {
			k->type = T_REDIR;
			if (*p >= '0' && *p <= '9')
				k->fd = *p++ - '0';
			if (*p == '<') {
				k->rtype = p[1] == '&' ? R_DUP : R_IN;
				p += p[1] == '&' ? 2 : 1;
				if (k->fd < 0)
					k->fd = 0;
			} else {
				k->rtype = p[1] == '>' ? R_APPEND : p[1] == '&' ? R_DUP : R_OUT;
				p += k->rtype == R_OUT ? 1 : 2;
				if (k->fd < 0)
					k->fd = 1;
			}
			continue;
		}
		k->type = T_WORD;
		k->s = w;
		while (*p && !strchr(" \t|&;<>", *p)) {
			if (*p == '\'' || *p == '"') {
				q = *p;
				*w++ = *p++;
				while (*p && *p != q) {
					if (q == '"' && *p == '\\' && p[1])
						*w++ = *p++;
					*w++ = *p++;
				}
				if (!*p)
					return syntax("unterminated quote");
				*w++ = *p++;
			} else if (*p == '\\' && p[1]) {
				*w++ = *p++;
				*w++ = *p++;
			} else {
				*w++ = *p++;
			}
		}
		*w++ = 0;
	}
}

static int parse(int nt)
{
	struct cmd *c = NULL;
	struct pipeline *pl = NULL;
	int nc = 0, np = 0, i, t;

	for (i = 0; i < nt; i++) {
		t = toks[i].type;
		if (!c) {
			if (t != T_WORD && t != T_REDIR)
				return unexpected(t);
			if (nc == CMD_MAX)
				return syntax("too many commands");
			c = &cmds[nc];
			memset(c, 0, sizeof *c);
			if (!pl) {
				pl = &pipes[np++];
				pl->first = nc;
				pl->n = 0;
				pl->next = T_SEMI;
			}
			nc++;
			pl->n++;
		}
		if (t == T_WORD) {
			if (c->nwords == ARG_MAX)
				return syntax("too many arguments");
			c->words[c->nwords++] = toks[i].s;
		} else if (t == T_REDIR) {
			if (i + 1 == nt || toks[i + 1].type != T_WORD)
				return syntax("missing file name");
			if (c->nr == REDIR_MAX)
				return syntax("too many redirections");
			c->r[c->nr].fd = toks[i].fd;
			c->r[c->nr].type = toks[i].rtype;
			c->r[c->nr].word = toks[i + 1].s;
			c->nr++;
			i++;
		} else if (t == T_PIPE) {
			c = NULL;
		} else {
			pl->next = t;
			c = NULL;
			pl = NULL;
		}
	}
	if (nt && (toks[nt - 1].type == T_PIPE || toks[nt - 1].type == T_AND || toks[nt - 1].type == T_OR))
		return syntax("unexpected end of line");
	return np;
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

static int open_redir(struct redir *r)
{
	char *v[1];
	int fd, src;

	if (expand(r->word, v, 1, EXP_KEEP) != 1) {
		dprintf(2, "bsh: %s: bad redirection\n", r->word);
		return -1;
	}
	if (r->type == R_DUP) {
		if (!strcmp(v[0], "-"))
			return close(r->fd), 0;
		if (v[0][0] < '0' || v[0][0] > '9' || v[0][1]) {
			dprintf(2, "bsh: %s: bad file descriptor\n", v[0]);
			return -1;
		}
		src = v[0][0] - '0';
		if (src != r->fd && dup2(src, r->fd) < 0) {
			dprintf(2, "bsh: %d: %s\n", src, strerror(errno));
			return -1;
		}
		return 0;
	}
	if (r->type == R_IN)
		fd = open(v[0], O_RDONLY);
	else
		fd = open(v[0], O_WRONLY | O_CREAT | (r->type == R_APPEND ? O_APPEND : O_TRUNC), 0644);
	if (fd < 0 || move_fd(fd, r->fd) < 0) {
		dprintf(2, "bsh: %s: %s\n", v[0], strerror(errno));
		if (fd >= 0 && fd != r->fd)
			close(fd);
		return -1;
	}
	return 0;
}

static void restore(struct cmd *c, int *saved, int n)
{
	while (n-- > 0) {
		if (saved[n] >= 0) {
			dup2(saved[n], c->r[n].fd);
			close(saved[n]);
		} else if (saved[n] == -2) {
			close(c->r[n].fd);
		}
	}
}

static int redirect(struct cmd *c, int *saved)
{
	int i;
	for (i = 0; i < c->nr; i++) {
		if (saved) {
			saved[i] = fcntl(c->r[i].fd, F_DUPFD_CLOEXEC, 10);
			if (saved[i] < 0 && errno == EBADF) {
				saved[i] = -2;
			} else if (saved[i] < 0) {
				dprintf(2, "bsh: %d: %s\n", c->r[i].fd, strerror(errno));
				restore(c, saved, i);
				return -1;
			}
		}
		if (open_redir(&c->r[i]) < 0) {
			if (saved)
				restore(c, saved, i + 1);
			return -1;
		}
	}
	return 0;
}

static int is_assignment(const char *w)
{
	int n = var_name_len(w);
	return n && w[n] == '=';
}

static int assignments(struct cmd *c)
{
	int i = 0;
	while (i < c->nwords && is_assignment(c->words[i]))
		i++;
	return i;
}

static int apply_assignments(struct cmd *c, int n, int export)
{
	char *v[1];
	int i, len;
	for (i = 0; i < n; i++) {
		len = var_name_len(c->words[i]);
		if (expand(c->words[i] + len + 1, v, 1, EXP_KEEP) != 1 ||
		    var_set(c->words[i], len, v[0], export) < 0) {
			dprintf(2, "bsh: %s: cannot assign\n", c->words[i]);
			return -1;
		}
	}
	return 0;
}

static int expand_words(struct cmd *c, int start, char **argv)
{
	int i, n, argc = 0;
	for (i = start; i < c->nwords; i++) {
		n = expand(c->words[i], argv + argc, ARG_MAX - argc, EXP_GLOB);
		if (n < 0) {
			dprintf(2, "bsh: too many arguments\n");
			return -1;
		}
		argc += n;
	}
	argv[argc] = NULL;
	return argc;
}

static void execute(char **argv)
{
	char path[4096];
	const char *p, *end, *dir;
	char **envp = var_environ();
	size_t len, nlen = strlen(argv[0]);
	int err = ENOENT;

	if (strchr(argv[0], '/')) {
		execve(argv[0], argv, envp);
		err = errno;
	} else {
		p = var_get("PATH", 4);
		if (!p)
			p = "/bin";
		for (;;) {
			end = strchr(p, ':');
			len = end ? (size_t)(end - p) : strlen(p);
			dir = len ? p : ".";
			if (!len)
				len = 1;
			if (len + nlen + 2 <= sizeof path) {
				memcpy(path, dir, len);
				path[len] = '/';
				strcpy(path + len + 1, argv[0]);
				execve(path, argv, envp);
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

static void child_exec(struct cmd *c)
{
	char *argv[ARG_MAX + 1];
	const struct builtin *b;
	int na = assignments(c), argc;

	expand_reset();
	argc = expand_words(c, na, argv);
	if (argc < 0 || apply_assignments(c, na, 1) < 0 || redirect(c, NULL) < 0)
		_exit(1);
	if (argc == 0)
		_exit(0);
	b = find_builtin(argv[0]);
	if (b)
		_exit(b->fn(argc, argv));
	execute(argv);
}

static void wait_fg(pid_t pid)
{
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	status = decode(st);
	if (interactive && WIFSIGNALED(st) && WTERMSIG(st) == SIGINT)
		write(2, "\n", 1);
}

static void run_simple(struct cmd *c)
{
	char *argv[ARG_MAX + 1];
	const struct builtin *b;
	int saved[REDIR_MAX];
	int na = assignments(c), argc;
	pid_t pid;

	expand_reset();
	argc = expand_words(c, na, argv);
	if (argc < 0) {
		status = 1;
		return;
	}
	if (argc == 0) {
		status = apply_assignments(c, na, 0) < 0 ? 1 : 0;
		if (status == 0 && c->nr) {
			if (redirect(c, saved) < 0)
				status = 1;
			else
				restore(c, saved, c->nr);
		}
		return;
	}
	b = find_builtin(argv[0]);
	if (b) {
		if (redirect(c, saved) < 0) {
			status = 1;
			return;
		}
		status = b->fn(argc, argv);
		restore(c, saved, c->nr);
		return;
	}
	pid = fork();
	if (pid < 0) {
		dprintf(2, "bsh: fork: %s\n", strerror(errno));
		status = 1;
		return;
	}
	if (pid == 0) {
		if (apply_assignments(c, na, 1) < 0 || redirect(c, NULL) < 0)
			_exit(1);
		execute(argv);
	}
	wait_fg(pid);
}

static void run_pipeline(struct pipeline *pl)
{
	struct cmd *c = &cmds[pl->first];
	pid_t pids[CMD_MAX], pid;
	int prev = -1, p[2], i, j, st = 0;

	if (pl->n == 1) {
		run_simple(c);
		return;
	}
	for (i = 0; i < pl->n; i++) {
		if (i < pl->n - 1 && pipe(p) < 0) {
			dprintf(2, "bsh: pipe: %s\n", strerror(errno));
			break;
		}
		pid = fork();
		if (pid < 0) {
			dprintf(2, "bsh: fork: %s\n", strerror(errno));
			if (i < pl->n - 1) {
				close(p[0]);
				close(p[1]);
			}
			break;
		}
		if (pid == 0) {
			if (prev >= 0)
				move_fd(prev, 0);
			if (i < pl->n - 1) {
				close(p[0]);
				move_fd(p[1], 1);
			}
			child_exec(&c[i]);
		}
		pids[i] = pid;
		if (prev >= 0)
			close(prev);
		prev = -1;
		if (i < pl->n - 1) {
			close(p[1]);
			prev = p[0];
		}
	}
	if (prev >= 0)
		close(prev);
	for (j = 0; j < i; j++)
		while (waitpid(pids[j], &st, 0) < 0 && errno == EINTR)
			;
	status = i < pl->n ? 1 : decode(st);
	if (interactive && WIFSIGNALED(st) && WTERMSIG(st) == SIGINT)
		write(2, "\n", 1);
}

static void run_chain(int i, int j)
{
	run_pipeline(&pipes[i]);
	for (; i < j; i++)
		if ((pipes[i].next == T_AND) == (status == 0))
			run_pipeline(&pipes[i + 1]);
}

static void run_background(int i, int j)
{
	pid_t pid = fork();
	int fd;

	if (pid < 0) {
		dprintf(2, "bsh: fork: %s\n", strerror(errno));
		status = 1;
		return;
	}
	if (pid == 0) {
		signal(SIGINT, SIG_IGN);
		signal(SIGQUIT, SIG_IGN);
		interactive = 0;
		njobs = 0;
		fd = open("/dev/null", O_RDONLY);
		if (fd >= 0)
			move_fd(fd, 0);
		run_chain(i, j);
		_exit(status);
	}
	last_bg = pid;
	if (njobs < JOB_MAX)
		jobs[njobs++] = pid;
	if (interactive)
		dprintf(2, "[%d]\n", pid);
	status = 0;
}

void job_reap(void)
{
	pid_t pid;
	int st, i;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
		for (i = 0; i < njobs && jobs[i] != pid; i++)
			;
		if (i == njobs)
			continue;
		jobs[i] = jobs[--njobs];
		if (interactive)
			dprintf(2, "[%d] done (%d)\n", pid, decode(st));
	}
}

int run_line(const char *line)
{
	int nt, np, i, j;

	if (strlen(line) >= LINE_MAX) {
		dprintf(2, "bsh: line too long\n");
		status = 2;
		return status;
	}
	nt = lex(line);
	np = nt < 0 ? -1 : parse(nt);
	if (np < 0) {
		status = 2;
		return status;
	}
	for (i = 0; i < np; i = j + 1) {
		for (j = i; pipes[j].next == T_AND || pipes[j].next == T_OR; j++)
			;
		if (pipes[j].next == T_BG)
			run_background(i, j);
		else
			run_chain(i, j);
	}
	return status;
}
