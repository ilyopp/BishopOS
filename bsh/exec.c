#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "bsh.h"

struct func {
	char *name;
	struct node *body;
	int exported;
	const char *file;
};

struct job {
	int id;
	pid_t pgid;
	pid_t *pids;
	int *sts, *raws;
	int npids;
	int done, stopped, fg, notified, pipefail, have_tm;
	char *cmd;
	struct termios tm;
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
int jc;
long cmd_seq;
static pid_t shell_pgid;
int opt_errexit, opt_xtrace, opt_nounset, opt_noglob, opt_pipefail;
int brk, cont, returning, loop_depth, func_depth, source_depth;
int funcs_changed;
int cmdsub_status = -1;
int abort_line;
static int src_depth;
char *arg0 = "bsh";
char *shell_name = "bsh";

int in_cond, trace_level;

static struct frame {
	char *name;
	const char *file, *source;
	int line;
} *frames;
static int nframes, framecap;

static struct func *funcs;
static int nfuncs, fcap;
static struct job *jobs;
static int njobs, jcap, cur_job, prev_job, inherited_jobs;
static struct arena *kept;
static int nkept;

static const char *keep_name(const char *s)
{
	static struct strv seen;
	int i;
	for (i = 0; i < seen.n; i++)
		if (!strcmp(seen.v[i], s))
			return seen.v[i];
	strv_push(&seen, xstrdup(s));
	return seen.v[seen.n - 1];
}

static const char *func_file(struct node *body)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (funcs[i].body == body)
			return funcs[i].file;
	return arg0;
}

void frame_push(const char *name, const char *source)
{
	if (nframes == framecap)
		frames = xrealloc(frames, (framecap = framecap ? framecap * 2 : 16) * sizeof *frames);
	frames[nframes].name = xstrdup(name);
	frames[nframes].file = err_name;
	frames[nframes].source = source;
	frames[nframes++].line = err_line;
	frames_dirty = sources_dirty = 1;
}

void frame_pop(void)
{
	free(frames[--nframes].name);
	frames_dirty = sources_dirty = 1;
}

int frame_names(void)
{
	return func_depth ? nframes + script_file : 0;
}

const char *frame_name(int i)
{
	return i < nframes ? frames[nframes - 1 - i].name : "main";
}

int frame_sources(void)
{
	return nframes + script_file;
}

const char *frame_source(int i)
{
	return i < nframes ? frames[nframes - 1 - i].source : arg0;
}

int b_caller(int argc, char **argv)
{
	long n = argc > 1 ? strtol(argv[1], NULL, 10) : 0;
	const char *file;
	if (n < 0 || n >= nframes) {
		if (argc > 1)
			return 1;
		printf("0 NULL\n");
		return 0;
	}
	file = frames[nframes - 1 - n].file;
	if (argc > 1)
		printf("%d %s %s\n", frames[nframes - 1 - n].line, frame_name(n + 1), file ? file : "NULL");
	else
		printf("%d %s\n", frames[nframes - 1].line, file ? file : "NULL");
	return 0;
}

void trace_line(const char *text)
{
	struct sbuf b = { 0 }, pre = { 0 };
	const char *ps4 = var_get("PS4");
	int i, failed = exp_failed, sub = cmdsub_status, st = status;
	char *p;
	if (!opt_xtrace)
		return;
	opt_xtrace = 0;
	prompt_text(ps4 ? ps4 : "", &pre);
	p = pre.s ? sb_take(&pre) : xstrdup("");
	opt_xtrace = 1;
	exp_failed = failed;
	cmdsub_status = sub;
	status = st;
	for (i = 0; *p && i < trace_level; i++)
		sb_putc(&b, *p);
	sb_puts(&b, p);
	sb_puts(&b, text);
	sb_putc(&b, '\n');
	write_all(2, b.s, b.len);
	free(b.s);
	free(pre.s);
	free(p);
}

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

static const long *timed;
static int timed_posix;

static void in_child(void)
{
	timed = NULL;
	trap_reset_child();
	if (jc) {
		signal(SIGTSTP, SIG_DFL);
		signal(SIGTTIN, SIG_DFL);
		signal(SIGTTOU, SIG_DFL);
		jc = 0;
	}
	interactive = 0;
	if (njobs)
		inherited_jobs = njobs;
	njobs = 0;
}

void shell_exit(int code)
{
	const long *from = timed;
	status = code;
	timed = NULL;
	if (from)
		time_print(from, timed_posix);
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
	const char *file = keep_name(nframes ? frames[nframes - 1].source : err_name ? err_name : arg0);
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name)) {
			funcs[i].body = body;
			funcs[i].file = file;
			return;
		}
	if (nfuncs == fcap) {
		fcap = fcap ? fcap * 2 : 16;
		funcs = xrealloc(funcs, fcap * sizeof *funcs);
	}
	funcs[nfuncs].name = xstrdup(name);
	funcs[nfuncs].body = body;
	funcs[nfuncs].exported = 0;
	funcs[nfuncs].file = file;
	nfuncs++;
}

int func_export(const char *name, int on)
{
	int i;
	for (i = 0; i < nfuncs; i++)
		if (!strcmp(funcs[i].name, name)) {
			funcs[i].exported = on;
			return 0;
		}
	return -1;
}

int func_exported(int i, char **name, char **text)
{
	if (i >= nfuncs)
		return -1;
	if (name && funcs[i].exported) {
		*name = funcs[i].name;
		*text = func_text(funcs[i].name, funcs[i].body);
	}
	return funcs[i].exported;
}

static void keep_arena(struct arena *a);

void func_import(const char *name, const char *text)
{
	struct parser *p = parser_new(text, NULL, 2, 1);
	struct arena a = { 0 };
	struct node *n, *more;
	size_t len = strcspn(name, "%");
	if (!strncmp(name + len, "%%=", 3) && parse_next(p, &a, &n) == P_OK && n->type == N_FUNC &&
	    strlen(n->name) == len && !strncmp(n->name, name, len) && parse_next(p, &a, &more) == P_EOF) {
		func_set(n->name, n->a);
		funcs[nfuncs - 1].file = "environment";
		func_export(n->name, 1);
		keep_arena(&a);
	}
	arena_free(&a);
	parser_free(p);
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

const char *func_name(int i)
{
	return i < nfuncs ? funcs[i].name : NULL;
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
		if (bodies > 1 && !funcs[order[i]].exported)
			continue;
		if (!bodies) {
			printf("declare -f %s\n", funcs[order[i]].name);
			continue;
		}
		s = func_text(funcs[order[i]].name, funcs[order[i]].body);
		fputs(s, stdout);
		free(s);
		if (bodies > 1)
			printf("declare -fx %s\n", funcs[order[i]].name);
	}
	free(order);
}

int call_function(struct node *body, int argc, char **argv, int flags)
{
	struct posave ps;
	char *traps[3];
	int saved_loop = loop_depth, st, *opts = local_opts;

	if (func_depth >= 1000) {
		sherr("%s: maximum function nesting level exceeded (1000)\n", argv[0]);
		return 1;
	}
	pos_save(&ps);
	pos_set(argc - 1, argv + 1);
	local_opts = NULL;
	local_push();
	frame_push(argv[0], func_file(body));
	func_depth++;
	frames_dirty = sources_dirty = 1;
	loop_depth = 0;
	trap_enter(traps);
	if (opt_functrace)
		trap_run(TRAP_DEBUG);
	exec_node(body, flags & F_COND);
	st = status;
	returning = brk = cont = 0;
	trap_run(TRAP_RETURN);
	trap_leave(traps);
	if (local_opts)
		opts_restore(local_opts);
	local_opts = opts;
	func_depth--;
	frame_pop();
	loop_depth = saved_loop;
	local_pop();
	pos_restore(&ps);
	return st;
}

static int tty_fd = -1;
static struct termios shell_tm;

static void pick_current(int id)
{
	int i;
	if (id)
		cur_job = id;
	prev_job = 0;
	for (i = njobs - 1; i >= 0; i--)
		if (jobs[i].id != cur_job && !jobs[i].done && !jobs[i].fg) {
			prev_job = jobs[i].id;
			break;
		}
}

static int jidx(int id)
{
	int i;
	for (i = 0; i < njobs; i++)
		if (jobs[i].id == id)
			return i;
	return -1;
}

static int new_job(pid_t *pids, int k, pid_t pgid, char *cmd, int fg)
{
	int id = 1, i;
	struct job *j;
	for (i = 0; i < njobs; i++)
		if (jobs[i].id >= id)
			id = jobs[i].id + 1;
	if (njobs == jcap) {
		jcap = jcap ? jcap * 2 : 16;
		jobs = xrealloc(jobs, jcap * sizeof *jobs);
	}
	j = &jobs[njobs++];
	memset(j, 0, sizeof *j);
	j->id = id;
	j->pgid = pgid;
	j->pids = xmalloc(k * sizeof *pids);
	memcpy(j->pids, pids, k * sizeof *pids);
	j->sts = xmalloc(k * sizeof *j->sts);
	j->raws = xmalloc(k * sizeof *j->raws);
	for (i = 0; i < k; i++)
		j->sts[i] = pids[i] > 0 ? -1 : 1;
	memset(j->raws, 0, k * sizeof *j->raws);
	j->npids = k;
	j->cmd = cmd;
	j->fg = fg;
	j->done = 1;
	for (i = 0; i < k; i++)
		if (j->sts[i] < 0)
			j->done = 0;
	if (!fg)
		pick_current(id);
	return id;
}

static void remove_job(int i)
{
	int id = jobs[i].id;
	free(jobs[i].pids);
	free(jobs[i].sts);
	free(jobs[i].raws);
	free(jobs[i].cmd);
	memmove(&jobs[i], &jobs[i + 1], (njobs - i - 1) * sizeof *jobs);
	njobs--;
	if (id == cur_job) {
		cur_job = prev_job;
		pick_current(0);
	} else if (id == prev_job) {
		pick_current(0);
	}
}

static int job_result(struct job *j)
{
	int k, st = j->sts[j->npids - 1];
	if (j->pipefail)
		for (k = 0; k < j->npids; k++)
			if (j->sts[k] > 0)
				st = j->sts[k];
	return st < 0 ? 0 : st;
}

static void coproc_done(pid_t pid);

static void job_status(pid_t pid, int st)
{
	int i, k;
	if (!WIFSTOPPED(st) && !WIFCONTINUED(st))
		coproc_done(pid);
	for (i = 0; i < njobs; i++)
		for (k = 0; k < jobs[i].npids; k++) {
			if (jobs[i].pids[k] != pid || jobs[i].sts[k] >= 0)
				continue;
			if (WIFSTOPPED(st)) {
				if (!jobs[i].stopped) {
					jobs[i].stopped = WSTOPSIG(st);
					jobs[i].notified = 0;
					if (tty_fd >= 0)
						tcgetattr(tty_fd, &jobs[i].tm);
					jobs[i].have_tm = 1;
				}
			} else if (WIFCONTINUED(st)) {
				jobs[i].stopped = 0;
			} else {
				int left = 0, m;
				jobs[i].sts[k] = decode(st);
				jobs[i].raws[k] = st;
				for (m = 0; m < jobs[i].npids; m++)
					if (jobs[i].sts[m] < 0)
						left = 1;
				if (!left)
					jobs[i].done = 1;
			}
			return;
		}
}

static const char *sig_text(int sig)
{
	static const char *const names[] = { "", "Hangup", "Interrupt", "Quit", "Illegal instruction",
		"Trace/breakpoint trap", "Aborted", "Bus error", "Floating point exception", "Killed",
		"User defined signal 1", "Segmentation fault", "User defined signal 2", "Broken pipe",
		"Alarm clock", "Terminated" };
	static char buf[24];
	if (sig > 0 && sig < (int)(sizeof names / sizeof *names))
		return names[sig];
	snprintf(buf, sizeof buf, "Signal %d", sig);
	return buf;
}

static void job_line(FILE *f, int i, int pids)
{
	char state[48], mark = jobs[i].id == cur_job ? '+' : jobs[i].id == prev_job ? '-' : ' ';
	struct job *j = &jobs[i];
	int raw = j->raws[j->npids - 1], st = job_result(j);
	if (j->done && WIFSIGNALED(raw))
		snprintf(state, sizeof state, "%s%s", sig_text(WTERMSIG(raw)), raw & 0x80 ? " (core dumped)" : "");
	else if (j->done && st)
		snprintf(state, sizeof state, "Exit %d", st);
	else if (j->stopped)
		snprintf(state, sizeof state, "%s", j->stopped == SIGTTIN ? "Stopped (tty input)" :
			 j->stopped == SIGTTOU ? "Stopped (tty output)" : "Stopped");
	else
		snprintf(state, sizeof state, "%s", j->done ? "Done" : "Running");
	if (pids)
		fprintf(f, "[%d]%c %5d %-27s%s%s\n", j->id, mark, (int)j->pids[j->npids - 1], state, j->cmd,
			!j->done && !j->stopped ? " &" : "");
	else
		fprintf(f, "[%d]%c  %-27s%s%s\n", j->id, mark, state, j->cmd, !j->done && !j->stopped ? " &" : "");
	j->notified = 1;
}

void job_reap(void)
{
	pid_t pid;
	int st, i;
	while ((pid = waitpid(-1, &st, WNOHANG | (jc ? WUNTRACED | WCONTINUED : 0))) > 0)
		job_status(pid, st);
	if (!interactive)
		return;
	for (i = 0; i < njobs;) {
		if (jobs[i].fg) {
			i++;
		} else if (jobs[i].done) {
			job_line(stderr, i, 0);
			remove_job(i);
		} else {
			if (jobs[i].stopped && !jobs[i].notified)
				job_line(stderr, i, 0);
			i++;
		}
	}
}

static int find_job(const char *spec);

void jobs_names(int kind, const char *word, struct strv *out)
{
	size_t n = strlen(word);
	char num[16];
	int i;
	for (i = 0; i < njobs; i++) {
		if (jobs[i].fg || (kind == 's') > (jobs[i].stopped != 0) || (kind == 'r' && (jobs[i].stopped || jobs[i].done)))
			continue;
		if (*word == '%')
			snprintf(num, sizeof num, "%%%d", jobs[i].id);
		if (*word == '%' ? !strncmp(num, word, n) : !strncmp(jobs[i].cmd, word, n))
			strv_push(out, *word == '%' ? xstrdup(num) : xstrndup(jobs[i].cmd, strcspn(jobs[i].cmd, " ")));
	}
}

int jobs_count(void)
{
	return njobs;
}

int jobs_list(int argc, char **argv)
{
	const char *c;
	int i, k, pids = 0, only = 0, st = 0, kept_jobs = njobs;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'l') {
				pids = 1;
			} else if (*c == 'p') {
				pids = 2;
			} else if (*c == 'r' || *c == 's') {
				only = *c;
			} else if (*c != 'n') {
				sherr("jobs: -%c: invalid option\n", *c);
				return 2;
			}
		}
	if (inherited_jobs && !njobs)
		njobs = inherited_jobs;
	else
		job_reap();
	for (k = i; k < argc; k++) {
		int j = find_job(argv[k]);
		if (j < 0) {
			sherr("jobs: %s: no such job\n", argv[k]);
			st = 1;
		} else if (pids == 2) {
			printf("%d\n", (int)(jobs[j].pgid ? jobs[j].pgid : jobs[j].pids[0]));
		} else {
			job_line(stdout, j, pids);
		}
	}
	for (k = 0; i == argc && k < njobs; k++) {
		if (jobs[k].fg || (only == 'r' && (jobs[k].stopped || jobs[k].done)) || (only == 's' && !jobs[k].stopped))
			continue;
		if (pids == 2)
			printf("%d\n", (int)(jobs[k].pgid ? jobs[k].pgid : jobs[k].pids[0]));
		else
			job_line(stdout, k, pids);
	}
	if (inherited_jobs && !kept_jobs) {
		njobs = 0;
		return st;
	}
	for (k = njobs - 1; i == argc && !only && pids != 2 && k >= 0; k--)
		if (jobs[k].done && !jobs[k].fg)
			remove_job(k);
	return st;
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

static int find_job(const char *spec)
{
	int i, n;
	if (!spec || !strcmp(spec, "%%") || !strcmp(spec, "%+") || !strcmp(spec, "%"))
		return jidx(cur_job);
	if (!strcmp(spec, "%-"))
		return jidx(prev_job);
	if (*spec == '%') {
		if (all_digits(spec + 1))
			return jidx(atoi(spec + 1));
		for (i = njobs - 1; i >= 0; i--)
			if (!jobs[i].fg && !strncmp(jobs[i].cmd, spec + 1, strlen(spec + 1)))
				return i;
		return -1;
	}
	if (!all_digits(spec))
		return -1;
	n = atoi(spec);
	for (i = 0; i < njobs; i++)
		if (!jobs[i].fg && n > 0 && (jobs[i].pids[jobs[i].npids - 1] == n || jobs[i].pgid == n))
			return i;
	return -1;
}

pid_t job_pid(const char *spec)
{
	int i = find_job(spec);
	if (i < 0)
		return 0;
	return jc && jobs[i].pgid ? -jobs[i].pgid : jobs[i].pids[jobs[i].npids - 1];
}

static void report_signal(int st)
{
	int sig;
	if (!WIFSIGNALED(st))
		return;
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

static int wait_id(int id, int intr)
{
	int i, k, st;
	pid_t pid;
	for (;;) {
		i = jidx(id);
		if (i < 0)
			return 127;
		if (jobs[i].done)
			return job_result(&jobs[i]);
		if (jobs[i].stopped)
			return 128 + jobs[i].stopped;
		if (jc && jobs[i].pgid) {
			pid = waitpid(-jobs[i].pgid, &st, WUNTRACED);
		} else {
			for (k = 0; jobs[i].sts[k] >= 0; k++)
				;
			pid = waitpid(jobs[i].pids[k], &st, WUNTRACED);
		}
		if (pid < 0) {
			if (errno != EINTR) {
				for (k = 0; k < jobs[i].npids; k++)
					if (jobs[i].sts[k] < 0)
						jobs[i].sts[k] = 127;
				jobs[i].done = 1;
				continue;
			}
			if (intr && sigint && interactive)
				return 130;
			if (intr && (k = trap_pending())) {
				trap_check();
				return -k;
			}
			continue;
		}
		job_status(pid, st);
	}
}

static int wait_next(int argc, char **argv, const char *var)
{
	char num[16];
	int i, k, n, st, *ids = NULL;
	pid_t pid;
	for (i = n = 0; i < (argc ? argc : njobs); i++) {
		k = argc ? find_job(argv[i]) : i;
		if (k < 0) {
			sherr("wait: %s: no such job\n", argv[i]);
			continue;
		}
		if (jobs[k].fg)
			continue;
		ids = xrealloc(ids, (n + 1) * sizeof *ids);
		ids[n++] = jobs[k].id;
	}
	for (;;) {
		for (i = k = 0; i < n; i++) {
			int j = jidx(ids[i]);
			if (j < 0)
				continue;
			if (!jobs[j].done) {
				k++;
				continue;
			}
			st = job_result(&jobs[j]);
			snprintf(num, sizeof num, "%d", (int)jobs[j].pids[jobs[j].npids - 1]);
			if (var)
				var_set(var, num, 0);
			remove_job(j);
			free(ids);
			return st;
		}
		if (!k)
			break;
		pid = waitpid(-1, &st, 0);
		if (pid > 0) {
			job_status(pid, st);
		} else if (errno != EINTR) {
			break;
		} else if (sigint && interactive) {
			free(ids);
			return 130;
		} else if ((k = trap_pending())) {
			trap_check();
			free(ids);
			return 128 + k;
		}
	}
	free(ids);
	return 127;
}

int b_disown(int argc, char **argv)
{
	int i = 1, k, all = 0, hold = 0, running = 0, st = 0;
	const char *c;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'a')
				all = 1;
			else if (*c == 'h')
				hold = 1;
			else if (*c == 'r')
				running = 1;
			else {
				sherr("disown: -%c: invalid option\n", *c);
				return 2;
			}
		}
	if (i == argc && (all || running)) {
		for (k = njobs - 1; k >= 0 && !hold; k--)
			if (!jobs[k].fg && (!running || (!jobs[k].stopped && !jobs[k].done)))
				remove_job(k);
		return 0;
	}
	do {
		k = find_job(i < argc ? argv[i] : NULL);
		if (k < 0) {
			sherr("disown: %s: no such job\n", i < argc ? argv[i] : "current");
			st = 1;
		} else if (!hold) {
			remove_job(k);
		}
	} while (++i < argc);
	return st;
}

static int wait_all(int argc, char **argv);
static void coproc_sweep(void);

int jobs_wait(int argc, char **argv)
{
	const char *var = NULL, *c;
	int i, next = 0, st;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'n') {
				next = 1;
			} else if (*c == 'p') {
				var = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : "";
				if (!is_name(var)) {
					sherr("wait: `%s': not a valid identifier\n", var);
					return 1;
				}
				var_unset(var);
				break;
			} else if (*c != 'f') {
				sherr("wait: -%c: invalid option\n", *c);
				return 2;
			}
		}
	}
	trap_restart(0);
	if (next)
		st = wait_next(argc - i, argv + i, var);
	else
		st = wait_all(argc - i + 1, argv + i - 1);
	trap_restart(1);
	coproc_sweep();
	return st;
}

static int wait_all(int argc, char **argv)
{
	int i, j, id, st = 0;
	if (argc < 2) {
		for (i = 0; i < njobs; i++) {
			if (jobs[i].fg || jobs[i].stopped || jobs[i].done)
				continue;
			id = jobs[i].id;
			st = wait_id(id, 1);
			if (st == 130 && sigint)
				return 130;
			if (st < 0)
				return 128 - st;
			i = -1;
		}
		for (i = 0; i < njobs;)
			if (jobs[i].done && !jobs[i].fg)
				remove_job(i);
			else
				i++;
		return 0;
	}
	for (i = 1; i < argc; i++) {
		j = find_job(argv[i]);
		if (j < 0) {
			if (argv[i][0] == '%')
				sherr("wait: %s: no such job\n", argv[i]);
			else if (all_digits(argv[i]))
				sherr("wait: pid %s is not a child of this shell\n", argv[i]);
			else
				sherr("wait: `%s': not a pid or valid job spec\n", argv[i]);
			st = argv[i][0] == '%' || all_digits(argv[i]) ? 127 : 1;
			continue;
		}
		id = jobs[j].id;
		st = wait_id(id, 1);
		if (st < 0)
			return 128 - st;
		j = jidx(id);
		if (j >= 0 && jobs[j].done)
			remove_job(j);
	}
	return st;
}

static void job_child(pid_t pgid, int fg)
{
	if (!jc)
		return;
	setpgid(0, pgid);
	if (fg)
		tcsetpgrp(tty_fd, getpgrp());
}

static void job_parent(pid_t pid, pid_t pgid)
{
	if (jc)
		setpgid(pid, pgid ? pgid : pid);
}

static char *argv_line(char **argv)
{
	struct sbuf b = { 0 };
	int i;
	for (i = 0; argv && argv[i]; i++) {
		if (i)
			sb_putc(&b, ' ');
		sb_puts(&b, argv[i]);
	}
	sb_putc(&b, 0);
	b.len--;
	return sb_take(&b);
}

static int fg_wait(int id, int *sts)
{
	int i, st, k;
	i = jidx(id);
	if (jc)
		tcsetpgrp(tty_fd, jobs[i].pgid);
	st = wait_id(id, 0);
	i = jidx(id);
	if (jc) {
		tcsetpgrp(tty_fd, shell_pgid);
		if (jobs[i].stopped)
			tcgetattr(tty_fd, &jobs[i].tm);
		tcsetattr(tty_fd, TCSADRAIN, &shell_tm);
	}
	if (jobs[i].stopped) {
		jobs[i].fg = 0;
		pick_current(id);
		write(2, "\n", 1);
		job_line(stderr, i, 0);
		for (k = 0; sts && k < jobs[i].npids; k++)
			sts[k] = jobs[i].sts[k] >= 0 ? jobs[i].sts[k] : st;
		return st;
	}
	report_signal(jobs[i].raws[jobs[i].npids - 1]);
	for (k = 0; sts && k < jobs[i].npids; k++)
		sts[k] = jobs[i].sts[k];
	remove_job(i);
	return st;
}

static int wait_group(pid_t *pids, int k, int *sts, struct node *n, char **argv)
{
	int id = new_job(pids, k, jc ? pids[0] : 0, n ? node_line(n) : argv_line(argv), 1);
	jobs[jidx(id)].pipefail = opt_pipefail;
	return fg_wait(id, sts);
}

static int wait_fg(pid_t pid, struct node *n, char **argv)
{
	return wait_group(&pid, 1, NULL, n, argv);
}

int jobs_stopped(void)
{
	int i;
	job_reap();
	for (i = 0; i < njobs; i++)
		if (jobs[i].stopped && !jobs[i].done)
			return 1;
	return 0;
}

int exit_blocked(void)
{
	static long warned_at = -10;
	if (!jc || !jobs_stopped() || cmd_seq == warned_at + 1)
		return 0;
	warned_at = cmd_seq;
	dprintf(2, "There are stopped jobs.\n");
	return 1;
}

int job_fg(int argc, char **argv, int bg)
{
	const char *who = bg ? "bg" : "fg";
	char spec[32];
	const char *s = argc > 1 ? argv[1] : NULL;
	int j, id;
	if (!jc) {
		sherr("%s: no job control\n", who);
		return 1;
	}
	if (s && all_digits(s) && strlen(s) < 20) {
		snprintf(spec, sizeof spec, "%%%s", s);
		s = spec;
	}
	j = find_job(s);
	if (j < 0 || jobs[j].fg) {
		sherr("%s: %s: no such job\n", who, argc > 1 ? argv[1] : "current");
		return 1;
	}
	id = jobs[j].id;
	if (jobs[j].done) {
		sherr("%s: job has terminated\n", who);
		remove_job(j);
		return 1;
	}
	pick_current(id);
	if (bg) {
		if (!jobs[j].stopped) {
			sherr("bg: job %d already in background\n", id);
			return 0;
		}
		jobs[j].stopped = 0;
		printf("[%d]+ %s &\n", id, jobs[j].cmd);
		fflush(stdout);
		kill(-jobs[j].pgid, SIGCONT);
		return 0;
	}
	printf("%s\n", jobs[j].cmd);
	fflush(stdout);
	jobs[j].fg = 1;
	tcsetpgrp(tty_fd, jobs[j].pgid);
	if (jobs[j].have_tm)
		tcsetattr(tty_fd, TCSADRAIN, &jobs[j].tm);
	if (jobs[j].stopped) {
		jobs[j].stopped = 0;
		kill(-jobs[j].pgid, SIGCONT);
	}
	return fg_wait(id, NULL);
}

void job_init(void)
{
	pid_t pg;
	int fd;
	if (!isatty(0))
		return;
	fd = fcntl(0, F_DUPFD_CLOEXEC, 255);
	if (fd < 0)
		return;
	while ((pg = tcgetpgrp(fd)) >= 0 && pg != getpgrp())
		kill(-getpgrp(), SIGTTIN);
	signal(SIGTSTP, SIG_IGN);
	signal(SIGTTIN, SIG_IGN);
	signal(SIGTTOU, SIG_IGN);
	shell_pgid = getpid();
	if (getpgrp() != shell_pgid)
		setpgid(0, shell_pgid);
	if (tcsetpgrp(fd, shell_pgid) < 0) {
		signal(SIGTSTP, SIG_DFL);
		signal(SIGTTIN, SIG_DFL);
		signal(SIGTTOU, SIG_DFL);
		close(fd);
		return;
	}
	tcgetattr(fd, &shell_tm);
	tty_fd = fd;
	jc = 1;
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

static int keep_fd(const char *var, int fd, int owned)
{
	char num[16];
	int d = fcntl(fd, F_DUPFD, 10);
	if (owned)
		close(fd);
	if (d < 0) {
		sherr("%s: %s\n", var, strerror(errno));
		return -1;
	}
	snprintf(num, sizeof num, "%d", d);
	if (ref_set(var, num, 0) == 0)
		return 0;
	close(d);
	return -1;
}

static int place_fd(int fd, int to)
{
	if (fd == to)
		return fcntl(fd, F_SETFD, 0);
	if (dup2(fd, to) < 0) {
		sherr("%d: %s\n", to, strerror(errno));
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

static char *redir_body(struct redir *r)
{
	const char *body = r->body ? r->body : "";
	struct sbuf b = { 0 };
	char *word;
	if (r->type == R_HEREDOC)
		return r->quoted ? xstrdup(body) : expand_heredoc(body);
	word = expand_str(r->word);
	sb_puts(&b, word);
	sb_putc(&b, '\n');
	free(word);
	return sb_take(&b);
}

static int redir_text(struct redir *r, struct rstack *s)
{
	char *text = redir_body(r);
	int fd;
	if (exp_failed || (!r->var && save_fd(s, r->fd) < 0)) {
		free(text);
		return -1;
	}
	fd = text_fd(text);
	free(text);
	if (r->var && fd >= 0)
		return keep_fd(r->var, fd, 1);
	if (fd < 0) {
		sherr("cannot create here-document: %s\n", strerror(errno));
		return -1;
	}
	return place_fd(fd, r->fd);
}

static int names_fd(const char *word)
{
	size_t n = strlen(word);
	char *digits;
	int ok;
	if (!strcmp(word, "-") || all_digits(word))
		return 1;
	if (n < 2 || word[n - 1] != '-')
		return 0;
	digits = xstrndup(word, n - 1);
	ok = all_digits(digits);
	free(digits);
	return ok;
}

static int close_redir(struct redir *r, struct rstack *s)
{
	char *fd;
	int ret = -1;
	if (!r->var) {
		if (save_fd(s, r->fd) < 0)
			return -1;
		close(r->fd);
		return 0;
	}
	fd = ref_get(r->var);
	if (!fd || !all_digits(fd))
		sherr("%s: Bad file descriptor\n", r->var);
	else
		ret = close(atoi(fd));
	free(fd);
	return ret;
}

static int redir_fd(struct redir *r, struct rstack *s, const char *word)
{
	int from = atoi(word), move = word[strlen(word) - 1] == '-', ret;
	if (!strcmp(word, "-"))
		return close_redir(r, s);
	if (fcntl(from, F_GETFD) < 0) {
		sherr("%d: Bad file descriptor\n", from);
		return -1;
	}
	if (r->var) {
		ret = keep_fd(r->var, from, 0);
		if (move)
			close(from);
		return ret;
	}
	if (save_fd(s, r->fd) < 0)
		return -1;
	if (from == r->fd)
		return 0;
	if (dup2(from, r->fd) < 0) {
		sherr("%d: %s\n", from, strerror(errno));
		return -1;
	}
	if (move) {
		if (save_fd(s, from) < 0)
			return -1;
		close(from);
	}
	return 0;
}

static int redir_file(struct redir *r, struct rstack *s, int type, const char *path)
{
	int both = type == R_BOTH || type == R_BOTHAPP, flags = O_WRONLY | O_CREAT, fd;
	struct stat st;
	if (type == R_IN)
		flags = O_RDONLY;
	else if (type == R_RDWR)
		flags = O_RDWR | O_CREAT;
	else
		flags |= type == R_APPEND || type == R_BOTHAPP ? O_APPEND : O_TRUNC;
	if (opt_noclobber && (type == R_OUT || type == R_BOTH) && stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
		sherr("%s: cannot overwrite existing file\n", path);
		return -1;
	}
	if ((!r->var && save_fd(s, r->fd) < 0) || (both && save_fd(s, 2) < 0))
		return -1;
	fd = open(path, flags | O_CLOEXEC, 0666);
	if (fd < 0) {
		sherr("%s: %s\n", path, strerror(errno));
		return -1;
	}
	if (r->var)
		return keep_fd(r->var, fd, 1);
	if (place_fd(fd, r->fd) < 0)
		return -1;
	if (both)
		dup2(1, 2);
	return 0;
}

static int do_redir(struct redir *r, struct rstack *s)
{
	struct strv w = { 0 };
	int type = r->type, dup = type == R_DUPIN || type == R_DUPOUT, ret = -1;
	if (type == R_HEREDOC || type == R_HERESTR)
		return redir_text(r, s);
	if (expand_fields(r->word, &w) < 0 || w.n != 1) {
		if (!exp_failed)
			sherr("%s: ambiguous redirect\n", r->word);
	} else if (dup && names_fd(w.v[0])) {
		ret = redir_fd(r, s, w.v[0]);
	} else if (dup && (type == R_DUPIN || r->fd != 1)) {
		sherr("%s: ambiguous redirect\n", w.v[0]);
	} else {
		ret = redir_file(r, s, dup ? R_BOTH : type, w.v[0]);
	}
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
		local_declare(name, 0);
	if (base == n && vlen >= 2 && vraw[0] == '(' && vraw[vlen - 1] == ')') {
		trace_line(raw);
		r = expand_array_list(name, vraw, app);
	} else {
		v = expand_assign(vraw);
		if (opt_xtrace && !exp_failed) {
			struct sbuf b = { 0 };
			char *q = *v ? shell_quote(v) : xstrdup("");
			sb_puts(&b, target);
			sb_puts(&b, app ? "+=" : "=");
			sb_puts(&b, q);
			trace_line(b.s);
			free(b.s);
			free(q);
		}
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
				struct sbuf b = { 0 };
				char *e = expand_assign(v);
				sb_put(&b, w, v - w);
				sb_puts(&b, e);
				free(e);
				strv_push(argv, sb_take(&b));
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

static void trace(struct strv *argv)
{
	struct sbuf b = { 0 };
	char *q;
	int i;
	if (!opt_xtrace || !argv->n)
		return;
	for (i = 0; i < argv->n; i++) {
		q = shell_quote(argv->v[i] + (argv->v[i][0] == '\001'));
		if (i)
			sb_putc(&b, ' ');
		sb_puts(&b, q);
		free(q);
	}
	trace_line(b.s);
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

void paths_of(const char *name, struct strv *out)
{
	const char *p = var_get("PATH"), *end;
	struct stat st;
	struct sbuf b = { 0 };
	for (; p; p = end ? end + 1 : NULL) {
		end = strchr(p, ':');
		b.len = 0;
		sb_put(&b, p, end ? (size_t)(end - p) : strlen(p));
		if (!b.len)
			sb_putc(&b, '.');
		sb_putc(&b, '/');
		sb_puts(&b, name);
		if (stat(b.s, &st) == 0 && S_ISREG(st.st_mode) && access(b.s, X_OK) == 0)
			strv_push(out, xstrdup(b.s));
	}
	free(b.s);
}

static struct hashed {
	char *name, *path;
	int hits;
} *hashed;
static int nhashed;
static char *hashed_for;

static void hash_drop(int i)
{
	free(hashed[i].name);
	free(hashed[i].path);
	hashed[i] = hashed[--nhashed];
}

static struct hashed *hash_find(const char *name)
{
	const char *path = var_get("PATH");
	int i;
	if (!path)
		path = "";
	if (!hashed_for || strcmp(hashed_for, path)) {
		while (nhashed)
			hash_drop(nhashed - 1);
		free(hashed_for);
		hashed_for = xstrdup(path);
	}
	for (i = 0; i < nhashed; i++)
		if (!strcmp(hashed[i].name, name))
			return &hashed[i];
	return NULL;
}

static struct hashed *hash_add(const char *name, char *path)
{
	struct hashed *h = hash_find(name);
	if (h) {
		free(h->path);
		h->path = path;
		h->hits = 0;
		return h;
	}
	hashed = xrealloc(hashed, (nhashed + 1) * sizeof *hashed);
	h = &hashed[nhashed++];
	h->name = xstrdup(name);
	h->path = path;
	h->hits = 0;
	return h;
}

static const char *hash_path(const char *name)
{
	struct hashed *h;
	char *path;
	if (strchr(name, '/') || !option_get("hashall"))
		return NULL;
	h = hash_find(name);
	if (!h) {
		path = find_in_path(name);
		if (!path)
			return NULL;
		h = hash_add(name, path);
	}
	h->hits++;
	return h->path;
}

int b_hash(int argc, char **argv)
{
	const char *c, *path = NULL;
	struct hashed *h;
	int i, k, mode = 0, reusable = 0, st = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'r') {
				while (nhashed)
					hash_drop(nhashed - 1);
				mode = mode ? mode : 'r';
			} else if (*c == 'l') {
				reusable = 1;
			} else if (*c == 'd' || *c == 't') {
				mode = *c;
			} else if (*c == 'p') {
				path = c[1] ? c + 1 : i + 1 < argc ? argv[++i] : NULL;
				if (!path) {
					sherr("hash: -p: option requires an argument\n");
					return 2;
				}
				break;
			} else {
				sherr("hash: -%c: invalid option\n", *c);
				return 2;
			}
		}
	if (i == argc) {
		if (mode == 'r')
			return 0;
		if (mode) {
			sherr("hash: -%c: option requires an argument\n", mode);
			return 1;
		}
		hash_find("");
		if (!nhashed && !reusable)
			printf("hash: hash table empty\n");
		else if (!reusable)
			printf("hits\tcommand\n");
		for (k = 0; k < nhashed; k++)
			if (reusable)
				printf("builtin hash -p %s %s\n", hashed[k].path, hashed[k].name);
			else
				printf("%4d\t%s\n", hashed[k].hits, hashed[k].path);
		return 0;
	}
	for (k = argc - i; i < argc; i++) {
		char *found;
		h = hash_find(argv[i]);
		if (path) {
			hash_add(argv[i], xstrdup(path));
			continue;
		}
		if (mode == 'd' || mode == 't') {
			if (!h) {
				sherr("hash: %s: not found\n", argv[i]);
				st = 1;
			} else if (mode == 'd') {
				hash_drop(h - hashed);
			} else if (reusable) {
				printf("builtin hash -p %s %s\n", h->path, h->name);
			} else if (k > 1) {
				printf("%s\t%s\n", h->name, h->path);
			} else {
				printf("%s\n", h->path);
			}
			continue;
		}
		if (strchr(argv[i], '/') || func_get(argv[i]) || builtin_get(argv[i]))
			continue;
		found = find_in_path(argv[i]);
		if (found) {
			hash_add(argv[i], found);
		} else {
			sherr("hash: %s: not found\n", argv[i]);
			st = 1;
		}
	}
	return st;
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

static void exec_external(char **argv, const char *known)
{
	char **envp = var_environ();
	const char *p, *end;
	struct sbuf b = { 0 };
	size_t len;
	int err = ENOENT;

	if (known) {
		try_exec(known, argv, envp);
		if (errno != ENOENT)
			err = errno;
	}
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
	const char *path = hash_path(argv[0]);
	pid_t pid = fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		return 1;
	}
	if (pid == 0) {
		job_child(0, 1);
		in_child();
		exec_external(argv, path);
	}
	job_parent(pid, 0);
	return wait_fg(pid, NULL, argv);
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
	if (!strchr(argv->v[1], '/') || interactive || shopts[SO_EXECFAIL]) {
		char *path = find_in_path(argv->v[1]);
		if (!path) {
			sherr("exec: %s: not found\n", argv->v[1]);
			if (interactive || shopts[SO_EXECFAIL])
				return 127;
			shell_exit(127);
		}
		free(path);
	}
	trap_reset_child();
	exec_external(argv->v + 1, NULL);
	return 127;
}

static int run_simple(struct node *n, int flags)
{
	struct strv argv = { 0 };
	struct rstack rs = { 0 };
	struct node *f;
	builtin_fn b = NULL;
	const char *path;
	pid_t pid;
	int i, st = 0, cond = in_cond;

	exp_failed = 0;
	cmdsub_status = -1;
	if (expand_args(n, &argv) < 0) {
		strv_free(&argv);
		return exp_error();
	}
	if (!argv.n) {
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
	var_last_arg(argv.v[argv.n - 1]);
	if (!strcmp(argv.v[0], "exec")) {
		trace(&argv);
		st = do_exec(n, &argv);
		strv_free(&argv);
		return st;
	}
	f = func_get(argv.v[0]);
	if (!f)
		b = builtin_get(argv.v[0]);
	if (!f && !b && shopts[SO_AUTOCD] && interactive && argv.n == 1) {
		struct stat sb2;
		char *found = find_in_path(argv.v[0]);
		if (!found && stat(argv.v[0], &sb2) == 0 && S_ISDIR(sb2.st_mode)) {
			strv_push(&argv, argv.v[0]);
			argv.v[0] = xstrdup("--");
			strv_push(&argv, argv.v[1]);
			argv.v[1] = argv.v[0];
			argv.v[0] = xstrdup("cd");
			b = builtin_get("cd");
		}
		free(found);
	}
	if (f || b) {
		if (n->nassigns)
			local_push();
		for (i = 0; i < n->nassigns; i++)
			if (assign(n->assigns[i], 1, 1) < 0)
				st = -1;
		trace(&argv);
		in_cond = flags & F_COND;
		if (st < 0 || apply_redirs(n->redirs, n->nredirs, &rs) < 0)
			st = 1;
		else
			st = f ? call_function(f, argv.n, argv.v, flags) : b(argv.n, argv.v);
		in_cond = cond;
		restore_fds(&rs);
		if (n->nassigns)
			local_pop();
		strv_free(&argv);
		return st;
	}
	path = n->nassigns ? NULL : hash_path(argv.v[0]);
	pid = (flags & F_NOFORK) ? 0 : fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		strv_free(&argv);
		return 1;
	}
	if (pid == 0) {
		if (!(flags & F_NOFORK))
			job_child(0, 1);
		in_child();
		for (i = 0; i < n->nassigns; i++)
			if (assign(n->assigns[i], 1, 0) < 0)
				_exit(1);
		trace(&argv);
		if (apply_redirs(n->redirs, n->nredirs, NULL) < 0)
			_exit(1);
		exec_external(argv.v, path);
	}
	job_parent(pid, 0);
	st = wait_fg(pid, n, NULL);
	strv_free(&argv);
	return st;
}

static int run_pipe(struct node *n, int flags)
{
	struct node **el;
	struct node *m;
	pid_t *pids;
	int k = 1, i, in = -1, p[2], st = 0, last = 0, *sts, here = -1, saved;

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
		if (i == k - 1 && shopts[SO_LASTPIPE] && !jc) {
			saved = fcntl(0, F_DUPFD_CLOEXEC, 60);
			dup2(in, 0);
			close(in);
			here = exec_node(el[i], flags);
			if (saved >= 0) {
				dup2(saved, 0);
				close(saved);
			} else {
				close(0);
			}
			k--;
			break;
		}
		if (el[i]->type == N_SIMPLE && !opt_functrace)
			trap_run(TRAP_DEBUG);
		pids[i] = fork();
		if (pids[i] == 0) {
			job_child(i ? pids[0] : 0, 1);
			in_child();
			if (in > 0) {
				dup2(in, 0);
				close(in);
			}
			if (i < k - 1) {
				close(p[0]);
				if (p[1] != 1) {
					dup2(p[1], 1);
					close(p[1]);
				}
			}
			exec_node(el[i], (flags & ~F_COND) | F_NOFORK);
			shell_exit(status);
		}
		if (pids[i] > 0)
			job_parent(pids[i], pids[0]);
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
	sts = xmalloc((k + 2) * sizeof *sts);
	wait_group(pids, k, sts, n, NULL);
	if (here >= 0)
		sts[k++] = here;
	pipe_status(sts, k);
	for (i = 0; i < k; i++) {
		last = sts[i];
		if (opt_pipefail && last)
			st = last;
	}
	free(sts);
	if (!opt_pipefail && k)
		st = last;
	free(el);
	free(pids);
	return st;
}

static struct coproc {
	char *name;
	pid_t pid;
	int in, out;
	int ended;
} *coprocs;
static int ncoprocs;

static void coproc_done(pid_t pid)
{
	int i;
	for (i = 0; i < ncoprocs; i++)
		if (coprocs[i].pid == pid)
			coprocs[i].ended = 1;
}

static void coproc_close(int i)
{
	const char *v;
	int k;
	for (k = 0; k < 2; k++) {
		int fd = k ? coprocs[i].out : coprocs[i].in;
		v = arr_get(coprocs[i].name, k, NULL);
		if (fd >= 0 && v && atoi(v) == fd)
			close(fd);
	}
}

static void coproc_sweep(void)
{
	struct sbuf b = { 0 };
	const char *v;
	int i;
	for (i = ncoprocs - 1; i >= 0; i--) {
		if (!coprocs[i].ended)
			continue;
		coproc_close(i);
		sb_puts(&b, coprocs[i].name);
		sb_puts(&b, "_PID");
		v = var_get(b.s);
		if (v && atoi(v) == coprocs[i].pid) {
			var_unset(coprocs[i].name);
			var_unset(b.s);
		}
		b.len = 0;
		free(coprocs[i].name);
		coprocs[i] = coprocs[--ncoprocs];
	}
	free(b.s);
}

static int high_fd(int fd)
{
	int d = fcntl(fd, F_DUPFD_CLOEXEC, 50);
	return d < 0 ? fcntl(fd, F_DUPFD_CLOEXEC, 10) : d;
}

static int coproc_start(const char *name, int *fds)
{
	int p[2], q[2], i;
	coproc_sweep();
	for (i = 0; i < ncoprocs; i++)
		sherr("warning: coproc [%d:%s] still exists\n", (int)coprocs[i].pid, coprocs[i].name);
	if (pipe(p) < 0) {
		sherr("pipe: %s\n", strerror(errno));
		return -1;
	}
	if (pipe(q) < 0) {
		sherr("pipe: %s\n", strerror(errno));
		close(p[0]);
		close(p[1]);
		return -1;
	}
	fds[0] = high_fd(q[0]);
	fds[1] = high_fd(p[1]);
	fds[2] = high_fd(p[0]);
	fds[3] = high_fd(q[1]);
	close(p[0]);
	close(p[1]);
	close(q[0]);
	close(q[1]);
	for (i = 0; i < 4 && fds[i] >= 0; i++)
		;
	if (i < 4)
		sherr("coproc: %s\n", strerror(errno));
	else if (arr_clear(name, 1) == 0)
		return 0;
	for (i = 0; i < 4; i++)
		if (fds[i] >= 0)
			close(fds[i]);
	return -1;
}

static void coproc_add(const char *name, pid_t pid, int *fds)
{
	struct sbuf b = { 0 };
	char num[16];
	int i;
	close(fds[2]);
	close(fds[3]);
	for (i = 0; i < ncoprocs; i++) {
		if (coprocs[i].in == fds[0] || coprocs[i].in == fds[1])
			coprocs[i].in = -1;
		if (coprocs[i].out == fds[0] || coprocs[i].out == fds[1])
			coprocs[i].out = -1;
	}
	for (i = 0; i < 2; i++) {
		snprintf(num, sizeof num, "%d", fds[i]);
		arr_set(name, i, NULL, num, 0);
	}
	sb_puts(&b, name);
	sb_puts(&b, "_PID");
	snprintf(num, sizeof num, "%d", (int)pid);
	var_set(b.s, num, 0);
	free(b.s);
	coprocs = xrealloc(coprocs, (ncoprocs + 1) * sizeof *coprocs);
	coprocs[ncoprocs++] = (struct coproc){ xstrdup(name), pid, fds[0], fds[1], 0 };
}

static int run_bg(struct node *n)
{
	pid_t pid;
	int fd, id, fds[4], co = n->type == N_COPROC;
	if (co && coproc_start(n->name, fds) < 0)
		return 1;
	pid = fork();
	if (pid < 0) {
		sherr("fork: %s\n", strerror(errno));
		for (fd = 0; co && fd < 4; fd++)
			close(fds[fd]);
		return 1;
	}
	if (pid == 0) {
		int was = interactive, wasjc = jc;
		job_child(0, 0);
		in_child();
		if (!wasjc) {
			signal(SIGINT, SIG_IGN);
			signal(SIGQUIT, SIG_IGN);
		}
		if (co) {
			for (fd = 0; fd < ncoprocs; fd++)
				if (coprocs[fd].in != fds[0] && coprocs[fd].out != fds[1])
					coproc_close(fd);
			dup2(fds[2], 0);
			dup2(fds[3], 1);
			for (fd = 0; fd < 4; fd++)
				close(fds[fd]);
		} else if (!was) {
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
	job_parent(pid, 0);
	if (co)
		coproc_add(n->name, pid, fds);
	id = new_job(&pid, 1, jc ? pid : 0, node_line(co ? n : n->a), 0);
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
		if (!(flags & F_NOFORK)) {
			job_child(0, 1);
			in_child();
		}
		if (apply_redirs(n->redirs, n->nredirs, NULL) < 0)
			_exit(1);
		exec_node(n->a, flags & ~F_NOFORK);
		shell_exit(status);
	}
	job_parent(pid, 0);
	return wait_fg(pid, n, NULL);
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

static int loop_items(struct node *n, struct strv *items)
{
	int i;
	if (n->nwords < 0) {
		for (i = 0; i < pos_n; i++)
			strv_push(items, xstrdup(pos_v[i]));
		return 0;
	}
	exp_failed = 0;
	for (i = 0; i < n->nwords; i++)
		expand_fields(n->words[i], items);
	if (exp_failed)
		strv_free(items);
	return exp_failed ? -1 : 0;
}

static int digits(int n)
{
	int d = 1;
	while (n /= 10)
		d++;
	return d;
}

static int text_width(const char *s)
{
	int w = 0;
	for (; *s; s++)
		w += (*s & 0xC0) != 0x80;
	return w;
}

static void select_menu(struct strv *items)
{
	struct sbuf o = { 0 };
	char num[32];
	int i, k, w, max = 0, rows, cols, at, end;
	for (i = 0; i < items->n; i++)
		if ((w = text_width(items->v[i])) > max)
			max = w;
	max += digits(items->n) + 4;
	cols = term_width() / max;
	if (cols < 1)
		cols = 1;
	rows = (items->n + cols - 1) / cols;
	if (rows == 1)
		rows = items->n;
	for (i = 0; i < rows; i++) {
		at = 0;
		for (k = i; k < items->n; k += rows) {
			end = k - i;
			end = end / rows * max;
			while (at < end) {
				int tab = at / 8 != end / 8;
				sb_putc(&o, tab ? '\t' : ' ');
				at += tab ? 8 - at % 8 : 1;
			}
			w = k == i ? digits(rows) : digits(items->n);
			snprintf(num, sizeof num, "%*d) ", w, k + 1);
			sb_puts(&o, num);
			sb_puts(&o, items->v[k]);
			at += w + 2 + text_width(items->v[k]);
		}
		sb_putc(&o, '\n');
	}
	write_all(2, o.s, o.len);
	free(o.s);
}

static int run_select(struct node *n, int flags)
{
	struct strv items = { 0 };
	const char *ps, *reply;
	int st = 0, show = 1;
	long k;
	char *e;

	if (loop_items(n, &items) < 0)
		return exp_error();
	loop_depth++;
	while (items.n) {
		if (show)
			select_menu(&items);
		ps = var_get("PS3");
		if (!ps)
			ps = "#? ";
		write_all(2, ps, strlen(ps));
		if (b_read(1, (char *[]){ "read", NULL })) {
			if (!sigint)
				write_all(1, "\n", 1);
			st = sigint ? 130 : 1;
			break;
		}
		reply = var_get("REPLY");
		show = !reply || !*reply;
		if (show)
			continue;
		k = strtol(reply, &e, 10);
		if (*e || k < 1 || k > items.n)
			k = 0;
		if (var_set(n->name, k ? items.v[k - 1] : "", 0) < 0) {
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

static int run_for(struct node *n, int flags)
{
	struct strv items = { 0 };
	int i, st = 0;

	if (loop_items(n, &items) < 0)
		return exp_error();
	loop_depth++;
	for (i = 0; i < items.n; i++) {
		trap_run(TRAP_DEBUG);
		if (opt_xtrace) {
			char *h = head_line(n);
			trace_line(h);
			free(h);
		}
		if ((var_ref(n->name) ? var_set_ref(n->name, items.v[i], 0) : var_set(n->name, items.v[i], 0)) < 0) {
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

static void trace_arith(const char *e)
{
	struct sbuf b = { 0 };
	trap_run(TRAP_DEBUG);
	if (!opt_xtrace)
		return;
	sb_puts(&b, "(( ");
	sb_puts(&b, e);
	sb_puts(&b, " ))");
	trace_line(b.s);
	free(b.s);
}

static int arith_cond(const char *e, long *v)
{
	if (!*e) {
		*v = 1;
		return 0;
	}
	trace_arith(e);
	return arith_text(e, v);
}

static int run_fora(struct node *n, int flags)
{
	long v;
	int st = 0;
	if (*n->words[0])
		trace_arith(n->words[0]);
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
		if (*n->words[2])
			trace_arith(n->words[2]);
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
	int i, j, m, st = 0;
	if (opt_xtrace) {
		pat = head_line(n);
		trace_line(pat);
		free(pat);
	}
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
			if (!m)
				continue;
			st = n->items[i].body ? exec_node(n->items[i].body, flags) : 0;
			while (n->items[i].next == 1 && i + 1 < n->nitems && !stopped()) {
				i++;
				st = n->items[i].body ? exec_node(n->items[i].body, flags) : 0;
			}
			if (n->items[i].next != 2 || stopped()) {
				free(word);
				return st;
			}
			break;
		}
	}
	free(word);
	return st;
}

static int run_arith(struct node *n)
{
	long v;
	trace_arith(n->name);
	exp_failed = 0;
	if (arith_text(n->name, &v) < 0)
		return 1;
	return v ? 0 : 1;
}

static int dispatch(struct node *n, int flags)
{
	int sub = flags & ~F_NOFORK, st;
	if (n->type == N_SIMPLE || n->type == N_CASE || n->type == N_COND)
		trap_run(TRAP_DEBUG);
	switch (n->type) {
	case N_SIMPLE:
		return run_simple(n, flags);
	case N_PIPE:
		return run_pipe(n, sub);
	case N_TIME: {
		long from[3];
		const long *outer = timed;
		int posix = timed_posix;
		time_read(from);
		timed = from;
		timed_posix = n->nitems;
		st = n->a ? exec_node(n->a, sub) : 0;
		timed = outer;
		timed_posix = posix;
		time_print(from, n->nitems);
		return st;
	}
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
	case N_COPROC:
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
	case N_SELECT:
		return run_select(n, sub);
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

static struct procsub {
	int fd;
	pid_t pid;
} *procsubs;
static int nprocsubs;

static void procsub_end(int base)
{
	int st;
	while (nprocsubs > base) {
		struct procsub *ps = &procsubs[--nprocsubs];
		close(ps->fd);
		while (waitpid(ps->pid, &st, 0) < 0 && errno == EINTR)
			;
	}
}

char *run_procsub(const char *src, int reading)
{
	char buf[32];
	pid_t pid;
	int p[2];
	if (pipe(p) < 0) {
		sherr("pipe: %s\n", strerror(errno));
		return xstrdup("/dev/null");
	}
	pid = fork();
	if (pid == 0) {
		int mine = reading ? p[1] : p[0], k;
		for (k = 0; k < nprocsubs; k++)
			close(procsubs[k].fd);
		close(reading ? p[0] : p[1]);
		dup2(mine, reading ? 1 : 0);
		close(mine);
		in_child();
		opt_errexit = 0;
		src_depth = 0;
		in_cond = 0;
		trace_level++;
		nprocsubs = 0;
		run_source(src, NULL);
		shell_exit(status);
	}
	close(reading ? p[1] : p[0]);
	if (pid < 0) {
		close(reading ? p[0] : p[1]);
		sherr("fork: %s\n", strerror(errno));
		return xstrdup("/dev/null");
	}
	procsubs = xrealloc(procsubs, (nprocsubs + 1) * sizeof *procsubs);
	procsubs[nprocsubs].fd = reading ? p[0] : p[1];
	procsubs[nprocsubs++].pid = pid;
	snprintf(buf, sizeof buf, "/dev/fd/%d", reading ? p[0] : p[1]);
	return xstrdup(buf);
}

int exec_node(struct node *n, int flags)
{
	struct rstack rs = { 0 };
	int st, base = nprocsubs;

	if (!n || abort_line || (syntax_only && !interactive))
		return status;
	if (interactive && sigint)
		return status = 130;
	err_line = n->line;
	if (n->nredirs && n->type != N_SIMPLE && n->type != N_SUBSHELL) {
		exp_failed = 0;
		if (apply_redirs(n->redirs, n->nredirs, &rs) < 0) {
			restore_fds(&rs);
			procsub_end(base);
			return status = 1;
		}
		st = dispatch(n, flags & ~F_NOFORK);
		restore_fds(&rs);
	} else {
		st = dispatch(n, flags);
	}
	procsub_end(base);
	status = st;
	if (n->type == N_SIMPLE || n->type == N_SUBSHELL || n->type == N_ARITH || n->type == N_COND)
		pipe_status(&st, 1);
	trap_check();
	if (st && !(flags & F_COND) && !brk && !cont && !returning &&
	    (n->type == N_SIMPLE || n->type == N_PIPE || n->type == N_SUBSHELL ||
	     n->type == N_ARITH || n->type == N_COND)) {
		err_line = n->line;
		trap_run(TRAP_ERR);
		if (opt_errexit)
			shell_exit(st);
	}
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
	const char *saved_name = err_name, *from;
	int r, saved_fc = funcs_changed;

	if (name)
		err_name = name;
	src_depth++;
	for (;;) {
		funcs_changed = 0;
		from = parser_at(p);
		r = parse_next(p, &a, &n);
		if (opt_verbose && !interactive)
			write_all(2, from, parser_at(p) - from);
		if (r == P_EOF)
			break;
		if (r != P_OK) {
			status = 2;
			break;
		}
		exec_node(n, in_cond ? F_COND : 0);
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

int syntax_only;

int check_syntax(const char *text, const char *name)
{
	struct parser *p = parser_new(text, name, 0, 1);
	struct arena a = { 0 };
	struct node *n;
	int r;
	do {
		r = parse_next(p, &a, &n);
		arena_free(&a);
	} while (r == P_OK);
	parser_free(p);
	return r == P_EOF ? 0 : 2;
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
		if (jc) {
			in_child();
			signal(SIGTSTP, SIG_IGN);
			signal(SIGTTIN, SIG_IGN);
			signal(SIGTTOU, SIG_IGN);
		} else {
			in_child();
		}
		if (!shopts[SO_INHERIT] && !opt_posix)
			opt_errexit = 0;
		src_depth = 0;
		in_cond = 0;
		trace_level++;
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
