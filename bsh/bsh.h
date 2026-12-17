#ifndef BSH_H
#define BSH_H

#include <stddef.h>
#include <sys/types.h>

enum {
	N_SIMPLE, N_PIPE, N_NOT, N_AND, N_OR, N_SEQ, N_BG, N_SUBSHELL, N_BRACE,
	N_IF, N_WHILE, N_UNTIL, N_FOR, N_FORA, N_CASE, N_FUNC, N_ARITH, N_COND, N_TIME, N_SELECT, N_COPROC
};

enum {
	R_IN, R_OUT, R_APPEND, R_DUPIN, R_DUPOUT, R_RDWR, R_HEREDOC, R_HERESTR, R_BOTH, R_BOTHAPP, R_CLOBBER
};

enum {
	SO_AUTOCD, SO_DOTGLOB, SO_EXECFAIL, SO_ALIASES, SO_EXTGLOB, SO_FAILGLOB, SO_GLOBSTAR, SO_INHERIT,
	SO_LASTPIPE, SO_NOCASEGLOB, SO_NOCASEMATCH, SO_NULLGLOB, SO_PATSUB, SO_SHIFT, SO_SOURCEPATH,
	SO_XPGECHO, SO_COUNT
};

enum { TRAP_DEBUG = 65, TRAP_ERR, TRAP_RETURN, TRAP_MAX };

enum { P_OK, P_EOF, P_INCOMPLETE, P_ERROR };

#define F_COND   1
#define F_NOFORK 2

struct redir {
	int fd;
	int type;
	char *word;
	char *body;
	char *var;
	int quoted;
	int strip;
};

struct caseitem {
	char **pats;
	int npats;
	int next;
	struct node *body;
};

struct node {
	int type;
	int line;
	struct node *a;
	struct node *b;
	struct node *c;
	char **words;
	int nwords;
	char **assigns;
	int nassigns;
	struct redir **redirs;
	int nredirs;
	char *name;
	struct caseitem *items;
	int nitems;
};

struct strv {
	char **v;
	int n;
	int cap;
};

struct sbuf {
	char *s;
	size_t len;
	size_t cap;
};

struct chunk;

struct arena {
	struct chunk *head;
};

struct posave {
	char **v;
	int n;
};

struct parser;

extern int status;
extern int interactive;
extern pid_t last_bg;
extern pid_t shell_pid;
extern volatile int sigint;
extern int opt_errexit, opt_xtrace, opt_nounset, opt_noglob, opt_pipefail;
extern int opt_allexport, opt_brace, opt_errtrace, opt_functrace, opt_noclobber, opt_posix, opt_verbose;
extern int shopts[SO_COUNT];
extern int in_cond, trace_level, frames_dirty, sources_dirty;
extern int brk, cont, returning, loop_depth, func_depth, source_depth;
extern int funcs_changed;
extern int cmdsub_status;
extern int exp_failed;
extern char *arg0;
extern char *shell_name;
extern const char *err_name;
extern int err_line;
extern int abort_line;
extern int dash_c;
extern int script_file;
extern char **pos_v;
extern int pos_n;

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
void strv_push(struct strv *v, char *s);
void strv_free(struct strv *v);
void sb_put(struct sbuf *b, const char *s, size_t n);
void sb_putc(struct sbuf *b, char c);
void sb_puts(struct sbuf *b, const char *s);
char *sb_take(struct sbuf *b);
void *arena_alloc(struct arena *a, size_t n);
char *arena_strndup(struct arena *a, const char *s, size_t n);
void arena_free(struct arena *a);
int name_len(const char *s);
int is_name(const char *s);
int write_all(int fd, const char *s, size_t n);
char *shell_quote(const char *s);
char *single_quote(const char *s);
char *ansi_quote(const char *s);
char *full_quote(const char *s);
int has_ctrl(const char *s);
void sherr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

const char *var_get(const char *name);
int var_set(const char *name, const char *value, int export);
int var_unset(const char *name);
int var_append(const char *name, const char *add);
int var_export(const char *name, int on);
int var_readonly(const char *name);
int var_is_set(const char *name);
char **var_environ(void);
void var_list(int mode);
void var_init(char **env);
void local_push(void);
void local_declare(const char *name, int mode);
void local_pop(void);
int local_declared(const char *name);
int arr_kind(const char *name);
int arr_make(const char *name, int kind);
int arr_clear(const char *name, int kind);
int arr_set(const char *name, long idx, const char *key, const char *val, int append);
const char *arr_get(const char *name, long idx, const char *key);
int arr_unset(const char *name, long idx, const char *key);
long arr_max(const char *name);
int arr_count(const char *name);
int arr_list(const char *name, char ***vals, char ***keys);
void var_set_attr(const char *name, int attr, int on);
const char *var_ref(const char *name);
int var_set_ref(const char *name, const char *target, int ro);
void var_swap_global(const char *name);
void var_locals(void);
void var_drop_ref(const char *name, int whole);
void var_names(const char *prefix, struct strv *out);
void var_attrs(const char *name, char *f);
char *var_statement(const char *name, const char *val);
char *arr_pairs(const char *name);
void var_last_arg(const char *s);
void pipe_status(const int *sts, int n);
int pipe_copy(int **out);
int frame_names(void);
const char *frame_name(int i);
void frame_push(const char *name, const char *source);
int frame_sources(void);
const char *frame_source(int i);
void frame_pop(void);
int var_declared(const char *name);
int var_flags(const char *name, int *exported, int *readonly, int *integer);
void var_print_decl(const char *name);
void pos_set(int n, char **v);
void pos_save(struct posave *s);
void pos_restore(struct posave *s);
void pos_shift(int n);
const char *ifs(void);

struct parser *parser_new(const char *text, const char *name, int quiet, int line);
int parse_next(struct parser *p, struct arena *a, struct node **out);
void parser_free(struct parser *p);
const char *parser_at(struct parser *p);
int is_reserved(const char *s);

int expand_fields(const char *raw, struct strv *out);
char *expand_str(const char *raw);
char *expand_pattern(const char *raw);
char *expand_assign(const char *raw);
char *expand_heredoc(const char *body);
int glob_match(const char *pat, const char *s);
int cond_match(const char *pat, const char *s);
const char *ref_peek(const char *ref);
int ref_split(const char *ref, char **name, char **sub);
int subscript(const char *name, const char *sub, long *idx, char **key);
char *ref_get(const char *ref);
int ref_set(const char *ref, const char *val, int append);
int ref_unset(const char *ref);
int expand_array_list(const char *name, const char *raw, int append);

int arith_eval(const char *expr, long *out);
int arith_text(const char *raw, long *out);

int exec_node(struct node *n, int flags);
int run_source(const char *text, const char *name);
int check_source(const char *text, const char *name);
void run_cmdsub(const char *src, struct sbuf *out);
char *run_procsub(const char *src, int reading);
extern int syntax_only;
int check_syntax(const char *text, const char *name);
void job_reap(void);
void shell_exit(int code) __attribute__((noreturn));
char *find_in_path(const char *name);
void paths_of(const char *name, struct strv *out);
int run_external(char **argv);
struct node *func_get(const char *name);
int func_unset(const char *name);
int func_export(const char *name, int on);
int func_exported(int i, char **name, char **text);
void func_import(const char *name, const char *text);
void func_list(int bodies);
char *func_text(const char *name, struct node *fn);
void fmt_float(struct sbuf *o, char conv, const char *flags, int width, int prec, const char *arg, int *err);
int jobs_list(int argc, char **argv);
int jobs_count(void);
int job_fg(int argc, char **argv, int bg);
void job_init(void);
int jobs_stopped(void);
char *node_line(struct node *n);
char *head_line(struct node *n);
void trace_line(const char *text);
void prompt_text(const char *ps, struct sbuf *out);
void opts_init(void);
int option_get(const char *name);
int option_shopt(const char *name);
int option_set(const char *who, const char *name, int on);
int option_letter(char c, int on);
void option_list(int reusable);
char *option_flags(void);
int b_shopt(int argc, char **argv);
int *opts_save(void);
void opts_restore(int *v);
extern int *local_opts;
extern int login_shell;
int b_cd(int argc, char **argv);
int b_read(int argc, char **argv);
int term_width(void);
int b_pwd(int argc, char **argv);
int b_dirs(int argc, char **argv);
int b_pushd(int argc, char **argv);
int b_popd(int argc, char **argv);
int b_ulimit(int argc, char **argv);
int b_umask(int argc, char **argv);
int b_times(int argc, char **argv);
int b_mapfile(int argc, char **argv);
int b_hash(int argc, char **argv);
int b_caller(int argc, char **argv);
int b_disown(int argc, char **argv);
const char *cwd_get(void);
void cwd_init(const char *pwd);
int dirs_count(void);
const char *dirs_entry(int i);
void time_read(long *t);
void time_print(const long *from, int posix);
extern int jc;
extern long cmd_seq;
int exit_blocked(void);
int jobs_wait(int argc, char **argv);
pid_t job_pid(const char *spec);
int call_function(struct node *body, int argc, char **argv, int flags);

typedef int (*builtin_fn)(int, char **);
builtin_fn builtin_get(const char *name);
const char *builtin_name(int i);
const char *alias_get(const char *name);
int cond_eval(char **items, int n);
int test_eval(int argc, char **argv);
void trap_check(void);
void trap_exit(void);
void trap_run(int sig);
int trap_pending(void);
void trap_restart(int on);
void trap_enter(char **sv);
void trap_leave(char **sv);
void trap_reset_child(void);
void signals_init(void);
void builtins_init(void);
int read_file(const char *path, char **out);

int edit_line(const char *prompt, struct sbuf *line);
const char *edit_function(int i);
int b_bind(int argc, char **argv);

struct compl {
	struct strv v;
	size_t start;
	int files, nospace, nosort, again, raw;
	char quote, close;
};

extern int completion_fold;
void complete_at(const char *buf, size_t len, size_t pos, struct compl *c);
void complete_files(const char *word, int mode, struct strv *out);
int b_complete(int argc, char **argv);
int b_compgen(int argc, char **argv);
int b_compopt(int argc, char **argv);
const char *alias_name(int i);
const char *reserved_name(int i);
const char *func_name(int i);
const char *option_name(int i);
const char *shopt_name(int i);
const char *signal_name(int i);
void jobs_names(int kind, const char *word, struct strv *out);
void expand_words(const char *text, struct strv *out);
void history_add(const char *line);
void history_load(void);
int history_count(void);
int history_base(void);
int history_expand(const char *line, char **out);
char *history_last_word(int i);
char *history_edit(const char *ed, const char *text);
extern long history_typed;
int b_history(int argc, char **argv);
int b_fc(int argc, char **argv);
const char *history_entry(int i);
void history_clear(void);
void history_save(void);

#endif
