#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "bsh.h"

struct func {
	char *name;
	struct node *body;
};

struct job {
	int id;
	pid_t pid;
	int done;
	int st;
};

struct rsave {
	int fd;
	int dup;
};

struct rstack {
	struct rsave *v;
	int n;
	int cap;
};

int status;
pid_t last_bg;
pid_t shell_pid;
int opt_errexit, opt_xtrace, opt_nounset, opt_noglob, opt_pipefail;
int brk, cont, returning, loop_depth, func_depth, source_depth;
int funcs_changed;
int cmdsub_status = -1;
int abort_line;
static int src_depth;
char *arg0 = "bsh";

static struct func *funcs;
static int nfuncs, fcap;
static struct job *jobs;
static int njobs, jcap;
static struct arena *kept;
static int nkept;

static int decode(int st)
{
	if (WIFEXITED(st))
		return WEXITSTATUS(st);
	if (WIFSIGNALED(st))
		return 128 + WTERMSIG(st);
	return 1;
}

static int stopped(void)
{
	return brk || cont || returning || abort_line || (interactive && sigint);
}

static void in_child(void)
{
	trap_reset_child();
	interactive = 0;
	njobs = 0;
}

void shell_exit(int code)
{
	trap_exit();
	if (getpid() != shell_pid)
		_exit(code);
	if (interactive)
		history_save();
	exit(code);
}

struct node *func_get(const char *name)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name))
			return funcs[i].body;
	return NULL;
}

static void func_set(const char *name, struct node *body)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name)) {
			funcs[i].body = body;
			return;
		}
	if (nfuncs == fcap) {
		fcap = fcap ? fcap * 2 : 16;
		funcs = xrealloc(funcs, fcap * sizeof *funcs);
	}
	funcs[nfuncs].name = xstrdup(name);
	funcs[nfuncs].body = body;
	nfuncs++;
}

int func_unset(const char *name)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name)) {
			free(funcs[i].name);
			funcs[i] = funcs[--nfuncs];
			return 0;
		}
	return 1;
}

void func_list(int bodies)
{
	int *order = xmalloc((nfuncs + 1) * sizeof *order), i, j, t;
	char *s;
	for (i = 0; i < nfuncs; i++)
		order[i] = i;
	for (i = 1; i < nfuncs; i++) {
		t = order[i];
		for (j = i; j > 0 && strcmp(funcs[order[j - 1]].name, funcs[t].name) > 0; j--)
			order[j] = order[j - 1];
		order[j] = t;
	}
	for (i = 0; i < nfuncs; i++) {
		if (!bodies) {
			printf("declare -f %s\n", funcs[order[i]].name);
			continue;
		}
		s = func_text(funcs[order[i]].name, funcs[order[i]].body);
		fputs(s, stdout);
		free(s);
	}
	free(order);
}

int call_function(struct node *body, int argc, char **argv, int flags)
{
	struct posave ps;
	int saved_loop = loop_depth, st;

	if (func_depth >= 1000) {
		sherr("%s: maximum function nesting level exceeded (1000)\n", argv[0]);
		return 1;
	}
	pos_save(&ps);
	pos_set(argc - 1, argv + 1);
	local_push();
	func_depth++;
	loop_depth = 0;
	exec_node(body, flags & F_COND);
	st = status;
	returning = brk = cont = 0;
	func_depth--;
	loop_depth = saved_loop;
	local_pop();
	pos_restore(&ps);
	return st;
}

static int add_job(pid_t pid)
{
	int id = 1, i;
	for (i = 0; i < njobs; i++)
		if (jobs[i].id >= id)
			id = jobs[i].id + 1;
	if (njobs == jcap) {
		jcap = jcap ? jcap * 2 : 16;
		jobs = xrealloc(jobs, jcap * sizeof *jobs);
	}
	jobs[njobs].id = id;
	jobs[njobs].pid = pid;
	jobs[njobs].done = 0;
	jobs[njobs].st = 0;
	njobs++;
	return id;
}

static void remove_job(int i)
{
	memmove(&jobs[i], &jobs[i + 1], (njobs - i - 1) * sizeof *jobs);
	njobs--;
}

static void job_finished(pid_t pid, int st)
{
	int i;
	for (i = 0; i < njobs; i++)
		if (jobs[i].pid == pid) {
			jobs[i].done = 1;
			jobs[i].st = decode(st);
		}
}

void job_reap(void)
{
	pid_t pid;
	int st, i;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
		job_finished(pid, st);
	if (!interactive)
		return;
	for (i = 0; i < njobs;) {
		if (!jobs[i].done) {
			i++;
			continue;
		}
		if (jobs[i].st)
			dprintf(2, "[%d]  Exit %d\t\t%d\n", jobs[i].id, jobs[i].st, (int)jobs[i].pid);
		else
			dprintf(2, "[%d]  Done\t\t\t%d\n", jobs[i].id, (int)jobs[i].pid);
		remove_job(i);
	}
}

int jobs_list(void)
{
	int i;
	job_reap();
	for (i = 0; i < njobs;) {
		printf("[%d]  %s\t\t%d\n", jobs[i].id, jobs[i].done ? "Done" : "Running", (int)jobs[i].pid);
		if (jobs[i].done)
			remove_job(i);
		else
			i++;
	}
	return 0;
}

static int find_job(const char *spec)
{
	int i, n;
	if (*spec == '%') {
		n = spec[1] == '%' || spec[1] == '+' || !spec[1] ? (njobs ? jobs[njobs - 1].id : -1) : atoi(spec + 1);
		for (i = 0; i < njobs; i++)
			if (jobs[i].id == n)
				return i;
		return -1;
	}
	n = atoi(spec);
	for (i = 0; i < njobs; i++)
		if (jobs[i].pid == n)
			return i;
	return -1;
}

pid_t job_pid(const char *spec)
{
	int i = find_job(spec);
	return i < 0 ? -1 : jobs[i].pid;
}

static int wait_pid(pid_t pid)
{
	int st = 0;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR)
			return 127;
		if (sigint && interactive)
			return 130;
		trap_check();
	}
	return decode(st);
}

int jobs_wait(int argc, char **argv)
{
	int i, j, st = 0;
	if (argc < 2) {
		while (njobs) {
			if (!jobs[0].done)
				st = wait_pid(jobs[0].pid);
			if (st == 130 && sigint)
				return st;
			remove_job(0);
		}
		return 0;
	}
	for (i = 1; i < argc; i++) {
		j = find_job(argv[i]);
		if (j < 0) {
			sherr("wait: %s: no such job\n", argv[i]);
			st = 127;
			continue;
		}
		st = jobs[j].done ? jobs[j].st : wait_pid(jobs[j].pid);
		j = find_job(argv[i]);
		if (j >= 0)
			remove_job(j);
	}
	return st;
}

static int wait_fg(pid_t pid)
{
	int st = 0, sig;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR)
			return 127;
	}
	if (WIFSIGNALED(st)) {
		sig = WTERMSIG(st);
		if (sig == SIGINT && interactive) {
			write(2, "\n", 1);
			sigint = 1;
		} else if (sig == SIGSEGV) {
			dprintf(2, "Segmentation fault\n");
		} else if (sig == SIGKILL) {
			dprintf(2, "Killed\n");
		} else if (sig == SIGTERM && interactive) {
			dprintf(2, "Terminated\n");
		}
	}
	return decode(st);
}

static int save_fd(struct rstack *s, int fd)
{
	int d;
	if (!s)
		return 0;
	if (s->n == s->cap) {
		s->cap = s->cap ? s->cap * 2 : 8;
		s->v = xrealloc(s->v, s->cap * sizeof *s->v);
	}
	d = fcntl(fd, F_DUPFD_CLOEXEC, 60);
	if (d < 0 && errno != EBADF) {
		sherr("%d: %s\n", fd, strerror(errno));
		return -1;
	}
	s->v[s->n].fd = fd;
	s->v[s->n].dup = d < 0 ? -2 : d;
	s->n++;
	return 0;
}

static void restore_fds(struct rstack *s)
{
	struct rsave *r;
	while (s->n) {
		r = &s->v[--s->n];
		if (r->dup >= 0) {
			dup2(r->dup, r->fd);
			close(r->dup);
		} else {
			close(r->fd);
		}
	}
	free(s->v);
	s->v = NULL;
	s->cap = 0;
}

static int text_fd(const char *text)
{
	size_t len = strlen(text);
	int p[2];
	pid_t pid;

	if (pipe(p) < 0)
		return -1;
	fcntl(p[0], F_SETFD, 1);
	fcntl(p[1], F_SETFD, 1);
	if (len <= 32768) {
		write_all(p[1], text, len);
		close(p[1]);
		return p[0];
	}
	pid = fork();
	if (pid == 0) {
		close(p[0]);
		signal(SIGPIPE, SIG_DFL);
		write_all(p[1], text, len);
		_exit(0);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return -1;
	}
	return p[0];
}

static int all_digits(const char *s)
{
	if (!*s)
		return 0;
	for (; *s; s++)
		if (*s < '0' || *s > '9')
			return 0;
	return 1;
}

static int do_redir(struct redir *r, struct rstack *s)
{
	struct strv w = { 0 };
	struct sbuf b = { 0 };
	char *text, *word = NULL;
	int fd = -1, src, flags, type = r->type, tfd = r->fd, ret = -1;

	if (type == R_HEREDOC || type == R_HERESTR) {
		if (type == R_HEREDOC) {
			text = r->quoted ? xstrdup(r->body ? r->body : "") : expand_heredoc(r->body ? r->body : "");
		} else {
			sb_puts(&b, (text = expand_str(r->word)));
			free(text);
			sb_putc(&b, '\n');
			text = sb_take(&b);
		}
		if (exp_failed) {
			free(text);
			return -1;
		}
		if (save_fd(s, tfd) < 0) {
			free(text);
			return -1;
		}
		fd = text_fd(text);
		free(text);
		if (fd < 0) {
			sherr("cannot create here-document: %s\n", strerror(errno));
			return -1;
		}
		goto place;
	}
	if (expand_fields(r->word, &w) < 0 || w.n != 1) {
		if (!exp_failed)
			sherr("%s: ambiguous redirect\n", r->word);
		goto out;
	}
	word = w.v[0];
	if (type == R_DUPIN || type == R_DUPOUT) {
		if (!strcmp(word, "-")) {
			if (save_fd(s, tfd) == 0) {
				close(tfd);
				ret = 0;
			}
			goto out;
		}
		if (all_digits(word)) {
			src = atoi(word);
			if (fcntl(src, F_GETFD) < 0) {
				sherr("%s: Bad file descriptor\n", word);
				goto out;
			}
			if (save_fd(s, tfd) < 0)
				goto out;
			if (src != tfd && dup2(src, tfd) < 0) {
				sherr("%s: %s\n", word, strerror(errno));
				goto out;
			}
			ret = 0;
			goto out;
		}
		if (type == R_DUPOUT && tfd == 1) {
			type = R_BOTH;
		} else {
			sherr("%s: ambiguous redirect\n", word);
			goto out;
		}
	}
	switch (type) {
	case R_IN: flags = O_RDONLY; break;
	case R_RDWR: flags = O_RDWR | O_CREAT; break;
	case R_APPEND:
	case R_BOTHAPP: flags = O_WRONLY | O_CREAT | O_APPEND; break;
	default: flags = O_WRONLY | O_CREAT | O_TRUNC; break;
	}
	if (save_fd(s, tfd) < 0)
		goto out;
	if ((type == R_BOTH || type == R_BOTHAPP) && save_fd(s, 2) < 0)
		goto out;
	fd = open(word, flags | O_CLOEXEC, 0666);
	if (fd < 0) {
		sherr("%s: %s\n", word, strerror(errno));
		goto out;
	}
place:
	if (fd != tfd) {
		if (dup2(fd, tfd) < 0) {
			sherr("%d: %s\n", tfd, strerror(errno));
			close(fd);
			goto out;
		}
		close(fd);
	} else {
		fcntl(fd, F_SETFD, 0);
	}
	if (type == R_BOTH || type == R_BOTHAPP)
		dup2(1, 2);
	ret = 0;
out:
	strv_free(&w);
	return ret;
}

static int apply_redirs(struct redir **r, int n, struct rstack *s)
{
	int i;
	for (i = 0; i < n; i++)
		if (do_redir(r[i], s) < 0)
			return -1;
	return 0;
}

static int assignment_len(const char *w)
{
	int n = name_len(w), depth = 0;
	if (n && w[n] == '[') {
		for (n++; w[n]; n++) {
			if (w[n] == '[')
				depth++;
			else if (w[n] == ']' && depth-- == 0)
				break;
		}
		if (!w[n])
			return 0;
		n++;
	}
	if (n && w[n] == '=')
		return n;
	if (n && w[n] == '+' && w[n + 1] == '=')
		return n;
	return 0;
}

static int assign(const char *raw, int export, int declare_local)
{
	int n = assignment_len(raw), app = raw[n] == '+', r, base = name_len(raw);
	const char *vraw = raw + n + 1 + app;
	size_t vlen = strlen(vraw);
	char *target = xstrndup(raw, n), *name = xstrndup(raw, base), *v;

	if (declare_local)
		local_declare(name);
	if (base == n && vlen >= 2 && vraw[0] == '(' && vraw[vlen - 1] == ')') {
		r = expand_array_list(name, vraw, app);
	} else {
		v = expand_str(vraw);
		r = exp_failed ? -1 : ref_set(target, v, app);
		free(v);
	}
	if (!r && export)
		var_export(name, 1);
	free(target);
	free(name);
	return r;
}

static int is_decl(const char *s)
{
	return !strcmp(s, "export") || !strcmp(s, "local") || !strcmp(s, "declare") ||
	       !strcmp(s, "typeset") || !strcmp(s, "readonly");
}

static int expand_args(struct node *n, struct strv *argv)
{
	int i, decl = 0;
	for (i = 0; i < n->nwords; i++) {
		if (decl && assignment_len(n->words[i])) {
			const char *w = n->words[i], *v = w + assignment_len(w) + 1;
			size_t vl;
			if (w[assignment_len(w)] == '+')
				v++;
			vl = strlen(v);
			if (vl >= 2 && *v == '(' && v[vl - 1] == ')') {
				size_t wl = strlen(w);
				char *c = xmalloc(wl + 2);
				c[0] = '\001';
				memcpy(c + 1, w, wl + 1);
				strv_push(argv, c);
			} else {
				strv_push(argv, expand_str(w));
			}
		}
		else
			expand_fields(n->words[i], argv);
		if (exp_failed)
			return -1;
		if (argv->n && !decl && i == 0)
			decl = is_decl(argv->v[0]);
	}
	return 0;
}

static void trace(struct node *n, struct strv *argv)
{
	struct sbuf b = { 0 };
	const char *ps4 = var_get("PS4");
	char *q;
	int i;
	if (!opt_xtrace)
		return;
	sb_puts(&b, ps4 ? ps4 : "+ ");
	for (i = 0; i < n->nassigns; i++) {
		sb_puts(&b, n->assigns[i]);
		sb_putc(&b, ' ');
	}
	for (i = 0; i < argv->n; i++) {
		q = shell_quote(argv->v[i]);
		sb_puts(&b, q);
		free(q);
		if (i + 1 < argv->n)
			sb_putc(&b, ' ');
	}
	sb_putc(&b, '\n');
	write_all(2, b.s, b.len);
	free(b.s);
}

char *find_in_path(const char *name)
{
	const char *p = var_get("PATH"), *end;
	struct stat st;
	struct sbuf b = { 0 };
	size_t len;

	if (strchr(name, '/'))
		return access(name, X_OK) == 0 ? xstrdup(name) : NULL;
	if (!p)
		p = "/bin";
	for (;;) {
		end = strchr(p, ':');
		len = end ? (size_t)(end - p) : strlen(p);
		b.len = 0;
		if (len)
			sb_put(&b, p, len);
		else
			sb_putc(&b, '.');
		sb_putc(&b, '/');
		sb_puts(&b, name);
		if (stat(b.s, &st) == 0 && S_ISREG(st.st_mode) && access(b.s, X_OK) == 0)
			return sb_take(&b);
		if (!end)
			break;
		p = end + 1;
	}
	free(b.s);
	return NULL;
}

static void try_exec(const char *path, char **argv, char **envp)
{
	char **v;
	int n;
	execve(path, argv, envp);
	if (errno != ENOEXEC)
		return;
	for (n = 0; argv[n]; n++)
		;
	v = xmalloc((n + 2) * sizeof *v);
	v[0] = "bsh";
	v[1] = (char *)path;
	memcpy(v + 2, argv + 1, n * sizeof *v);
	execve("/proc/self/exe", v, envp);
	errno = ENOEXEC;
}

static void exec_external(char **argv)
{
	char **envp = var_environ();
	const char *p, *end;
	struct sbuf b = { 0 };
	size_t len;
	int err = ENOENT;

	if (strchr(argv[0], '/')) {
		try_exec(argv[0], argv, envp);
		err = errno;
	} else {
		p = var_get("PATH");
		if (!p)
			p = "/bin";
		for (;;) {
			end = strchr(p, ':');
			len = end ? (size_t)(end - p) : strlen(p);
			b.len = 0;
			if (len)
				sb_put(&b, p, len);
			else
				sb_putc(&b, '.');
			sb_putc(&b, '/');
			sb_puts(&b, argv[0]);
			try_exec(b.s, argv, envp);
			if (errno != ENOENT && errno != ENOTDIR)
				err = errno;
			if (!end)
				break;
			p = end + 1;
		}
		free(b.s);
	}
	if (err == ENOENT) {
		sherr("%s: %s\n", argv[0], strchr(argv[0], '/') ? "No such file or directory" : "command not found");
		_exit(127);
	}
	sherr("%s: %s\n", argv[0], err == EACCES ? "Permission denied" : strerror(err));
	_exit(126);
}

int run_external(char **argv)
{
	pid_t pid = fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		return 1;
	}
	if (pid == 0) {
		in_child();
		exec_external(argv);
	}
	return wait_fg(pid);
}

static int exp_error(void)
{
	if (exp_failed == 2 && !interactive)
		shell_exit(1);
	abort_line = 1;
	return 1;
}

static int do_exec(struct node *n, struct strv *argv)
{
	int i;
	if (apply_redirs(n->redirs, n->nredirs, NULL) < 0)
		return 1;
	if (argv->n < 2)
		return 0;
	for (i = 0; i < n->nassigns; i++)
		assign(n->assigns[i], 1, 0);
	trap_reset_child();
	exec_external(argv->v + 1);
	return 127;
}

static int run_simple(struct node *n, int flags)
{
	struct strv argv = { 0 };
	struct rstack rs = { 0 };
	struct node *f;
	builtin_fn b = NULL;
	pid_t pid;
	int i, st = 0;

	exp_failed = 0;
	cmdsub_status = -1;
	if (expand_args(n, &argv) < 0) {
		strv_free(&argv);
		return exp_error();
	}
	if (!argv.n) {
		trace(n, &argv);
		for (i = 0; i < n->nassigns; i++)
			if (assign(n->assigns[i], 0, 0) < 0) {
				strv_free(&argv);
				if (!exp_failed)
					exp_failed = 1;
				return exp_error();
			}
		st = cmdsub_status >= 0 ? cmdsub_status : 0;
		if (apply_redirs(n->redirs, n->nredirs, &rs) < 0)
			st = 1;
		restore_fds(&rs);
		strv_free(&argv);
		return st;
	}
	trace(n, &argv);
	if (!strcmp(argv.v[0], "exec")) {
		st = do_exec(n, &argv);
		strv_free(&argv);
		return st;
	}
	f = func_get(argv.v[0]);
	if (!f)
		b = builtin_get(argv.v[0]);
	if (f || b) {
		if (n->nassigns)
			local_push();
		for (i = 0; i < n->nassigns; i++)
			if (assign(n->assigns[i], 1, 1) < 0)
				st = -1;
		if (st < 0 || apply_redirs(n->redirs, n->nredirs, &rs) < 0)
			st = 1;
		else
			st = f ? call_function(f, argv.n, argv.v, flags) : b(argv.n, argv.v);
		restore_fds(&rs);
		if (n->nassigns)
			local_pop();
		strv_free(&argv);
		return st;
	}
	pid = (flags & F_NOFORK) ? 0 : fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		strv_free(&argv);
		return 1;
	}
	if (pid == 0) {
		in_child();
		for (i = 0; i < n->nassigns; i++)
			if (assign(n->assigns[i], 1, 0) < 0)
				_exit(1);
		if (apply_redirs(n->redirs, n->nredirs, NULL) < 0)
			_exit(1);
		exec_external(argv.v);
	}
	strv_free(&argv);
	return wait_fg(pid);
}

static int run_pipe(struct node *n, int flags)
{
	struct node **el;
	struct node *m;
	pid_t *pids;
	int k = 1, i, in = -1, p[2], st = 0, last = 0;

	for (m = n; m->type == N_PIPE; m = m->a)
		k++;
	el = xmalloc(k * sizeof *el);
	pids = xmalloc(k * sizeof *pids);
	for (m = n, i = k - 1; m->type == N_PIPE; m = m->a)
		el[i--] = m->b;
	el[0] = m;
	for (i = 0; i < k; i++) {
		if (i < k - 1 && pipe(p) < 0) {
			sherr("pipe: %s\n", strerror(errno));
			k = i;
			st = 1;
			break;
		}
		pids[i] = fork();
		if (pids[i] == 0) {
			in_child();
			if (in >= 0) {
				dup2(in, 0);
				close(in);
			}
			if (i < k - 1) {
				close(p[0]);
				dup2(p[1], 1);
				close(p[1]);
			}
			exec_node(el[i], (flags & ~F_COND) | F_NOFORK);
			shell_exit(status);
		}
		if (in >= 0)
			close(in);
		if (i < k - 1) {
			close(p[1]);
			in = p[0];
		}
		if (pids[i] < 0) {
			sherr("fork: %s\n", strerror(errno));
			if (i < k - 1)
				close(in);
			k = i;
			st = 1;
			break;
		}
	}
	for (i = 0; i < k; i++) {
		last = wait_fg(pids[i]);
		if (opt_pipefail && last)
			st = last;
	}
	if (!opt_pipefail && k)
		st = last;
	free(el);
	free(pids);
	return st;
}

static int run_bg(struct node *n)
{
	pid_t pid = fork();
	int fd, id;
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		return 1;
	}
	if (pid == 0) {
		int was = interactive;
		in_child();
		signal(SIGINT, SIG_IGN);
		signal(SIGQUIT, SIG_IGN);
		if (!was) {
			fd = open("/dev/null", O_RDONLY);
			if (fd > 0) {
				dup2(fd, 0);
				close(fd);
			}
		}
		exec_node(n->a, F_NOFORK);
		shell_exit(status);
	}
	last_bg = pid;
	id = add_job(pid);
	if (interactive)
		dprintf(2, "[%d] %d\n", id, (int)pid);
	return 0;
}

static int run_subshell(struct node *n, int flags)
{
	pid_t pid = (flags & F_NOFORK) ? 0 : fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		return 1;
	}
	if (pid == 0) {
		if (!(flags & F_NOFORK))
			in_child();
		if (apply_redirs(n->redirs, n->nredirs, NULL) < 0)
			_exit(1);
		exec_node(n->a, flags & ~F_NOFORK);
		shell_exit(status);
	}
	return wait_fg(pid);
}

static int loop_end(void)
{
	if (abort_line)
		return 1;
	if (brk) {
		brk--;
		return 1;
	}
	if (cont && --cont)
		return 1;
	return interactive && sigint;
}

static int run_for(struct node *n, int flags)
{
	struct strv items = { 0 };
	int i, st = 0;

	if (n->nwords < 0) {
		for (i = 0; i < pos_n; i++)
			strv_push(&items, xstrdup(pos_v[i]));
	} else {
		exp_failed = 0;
		for (i = 0; i < n->nwords; i++)
			expand_fields(n->words[i], &items);
		if (exp_failed) {
			strv_free(&items);
			return exp_error();
		}
	}
	loop_depth++;
	for (i = 0; i < items.n; i++) {
		if (var_set(n->name, items.v[i], 0) < 0) {
			st = 1;
			break;
		}
		st = exec_node(n->a, flags);
		if (loop_end() || returning)
			break;
	}
	loop_depth--;
	strv_free(&items);
	return st;
}

static int arith_cond(const char *e, long *v)
{
	if (!*e) {
		*v = 1;
		return 0;
	}
	return arith_text(e, v);
}

static int run_fora(struct node *n, int flags)
{
	long v;
	int st = 0;
	if (arith_text(n->words[0], &v) < 0)
		return 1;
	loop_depth++;
	for (;;) {
		if (arith_cond(n->words[1], &v) < 0) {
			st = 1;
			break;
		}
		if (!v)
			break;
		st = exec_node(n->a, flags);
		if (loop_end() || returning)
			break;
		if (arith_text(n->words[2], &v) < 0) {
			st = 1;
			break;
		}
	}
	loop_depth--;
	return st;
}

static int run_while(struct node *n, int flags)
{
	int st = 0, c;
	loop_depth++;
	for (;;) {
		c = exec_node(n->a, flags | F_COND);
		if (brk || cont) {
			if (loop_end())
				break;
			continue;
		}
		if (returning || abort_line || (interactive && sigint))
			break;
		if ((c == 0) != (n->type == N_WHILE))
			break;
		st = exec_node(n->b, flags);
		if (loop_end() || returning)
			break;
	}
	loop_depth--;
	return st;
}

static int run_case(struct node *n, int flags)
{
	char *word, *pat;
	int i, j, m;
	exp_failed = 0;
	word = expand_str(n->name);
	if (exp_failed) {
		free(word);
		return exp_error();
	}
	for (i = 0; i < n->nitems; i++) {
		for (j = 0; j < n->items[i].npats; j++) {
			pat = expand_pattern(n->items[i].pats[j]);
			m = glob_match(pat, word);
			free(pat);
			if (m) {
				free(word);
				return n->items[i].body ? exec_node(n->items[i].body, flags) : 0;
			}
		}
	}
	free(word);
	return 0;
}

static int run_arith(struct node *n)
{
	long v;
	if (opt_xtrace)
		dprintf(2, "%s(( %s ))\n", var_get("PS4") ? var_get("PS4") : "+ ", n->name);
	exp_failed = 0;
	if (arith_text(n->name, &v) < 0)
		return 1;
	return v ? 0 : 1;
}

static int dispatch(struct node *n, int flags)
{
	int sub = flags & ~F_NOFORK, st;
	switch (n->type) {
	case N_SIMPLE:
		return run_simple(n, flags);
	case N_PIPE:
		return run_pipe(n, sub);
	case N_NOT:
		return !exec_node(n->a, sub | F_COND);
	case N_AND:
	case N_OR:
		st = exec_node(n->a, sub | F_COND);
		if (stopped() || (st == 0) != (n->type == N_AND))
			return st;
		return exec_node(n->b, sub);
	case N_SEQ:
		exec_node(n->a, sub);
		if (stopped())
			return status;
		return exec_node(n->b, sub);
	case N_BG:
		return run_bg(n);
	case N_SUBSHELL:
		return run_subshell(n, flags);
	case N_BRACE:
		return exec_node(n->a, sub);
	case N_IF:
		st = exec_node(n->a, sub | F_COND);
		if (stopped())
			return st;
		if (st == 0)
			return exec_node(n->b, sub);
		if (n->c)
			return exec_node(n->c, sub);
		return 0;
	case N_WHILE:
	case N_UNTIL:
		return run_while(n, sub);
	case N_FOR:
		return run_for(n, sub);
	case N_FORA:
		return run_fora(n, sub);
	case N_CASE:
		return run_case(n, sub);
	case N_FUNC:
		func_set(n->name, n->a);
		funcs_changed = 1;
		return 0;
	case N_ARITH:
		return run_arith(n);
	case N_COND:
		exp_failed = 0;
		st = cond_eval(n->words, n->nwords);
		if (exp_failed)
			return exp_error();
		return st;
	}
	return 1;
}

int exec_node(struct node *n, int flags)
{
	struct rstack rs = { 0 };
	int st;

	if (!n || abort_line)
		return status;
	if (interactive && sigint)
		return status = 130;
	err_line = n->line;
	if (n->nredirs && n->type != N_SIMPLE && n->type != N_SUBSHELL) {
		exp_failed = 0;
		if (apply_redirs(n->redirs, n->nredirs, &rs) < 0) {
			restore_fds(&rs);
			return status = 1;
		}
		st = dispatch(n, flags & ~F_NOFORK);
		restore_fds(&rs);
	} else {
		st = dispatch(n, flags);
	}
	status = st;
	trap_check();
	if (opt_errexit && st && !(flags & F_COND) && !brk && !cont && !returning &&
	    (n->type == N_SIMPLE || n->type == N_PIPE || n->type == N_SUBSHELL ||
	     n->type == N_ARITH || n->type == N_COND))
		shell_exit(st);
	return st;
}

static void keep_arena(struct arena *a)
{
	kept = xrealloc(kept, (nkept + 1) * sizeof *kept);
	kept[nkept++] = *a;
	a->head = NULL;
}

int run_source(const char *text, const char *name)
{
	struct parser *p = parser_new(text, name, 0, name || !err_line ? 1 : err_line);
	struct arena a = { 0 };
	struct node *n;
	const char *saved_name = err_name;
	int r, saved_fc = funcs_changed;

	if (name)
		err_name = name;
	src_depth++;
	for (;;) {
		funcs_changed = 0;
		r = parse_next(p, &a, &n);
		if (r == P_EOF)
			break;
		if (r != P_OK) {
			status = 2;
			break;
		}
		exec_node(n, 0);
		if (funcs_changed)
			keep_arena(&a);
		else
			arena_free(&a);
		job_reap();
		if (abort_line && src_depth == 1)
			abort_line = 0;
		if (returning || brk || cont || abort_line || (interactive && sigint))
			break;
	}
	src_depth--;
	err_name = saved_name;
	funcs_changed = saved_fc;
	arena_free(&a);
	parser_free(p);
	return r == P_OK || r == P_EOF ? status : 2;
}

int check_source(const char *text, const char *name)
{
	struct parser *p = parser_new(text, name, 2, 1);
	struct arena a = { 0 };
	struct node *n;
	int r;
	do {
		r = parse_next(p, &a, &n);
		arena_free(&a);
	} while (r == P_OK);
	parser_free(p);
	return r;
}

void run_cmdsub(const char *src, struct sbuf *out)
{
	char buf[4096];
	ssize_t r;
	pid_t pid;
	int p[2], st = 0;

	if (pipe(p) < 0) {
		sherr("pipe: %s\n", strerror(errno));
		cmdsub_status = 1;
		return;
	}
	pid = fork();
	if (pid == 0) {
		close(p[0]);
		if (p[1] != 1) {
			dup2(p[1], 1);
			close(p[1]);
		}
		in_child();
		opt_errexit = 0;
		src_depth = 0;
		run_source(src, NULL);
		shell_exit(status);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		sherr("fork: %s\n", strerror(errno));
		cmdsub_status = 1;
		return;
	}
	for (;;) {
		r = read(p[0], buf, sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		sb_put(out, buf, r);
	}
	close(p[0]);
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	cmdsub_status = decode(st);
}
