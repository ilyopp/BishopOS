#ifndef BSH_H
#define BSH_H

#include <stddef.h>
#include <sys/types.h>

#define LINE_MAX  4096
#define ARG_MAX   256
#define CMD_MAX   64
#define REDIR_MAX 8

#define EXP_GLOB 1
#define EXP_KEEP 2

extern int status;
extern int interactive;
extern pid_t last_bg;
extern volatile int sigint;

int var_name_len(const char *s);
const char *var_get(const char *name, size_t len);
int var_set(const char *name, size_t len, const char *value, int export);
int var_export(const char *name, size_t len);
void var_unset(const char *name, size_t len);
void var_init(char **env);
char **var_environ(void);
void var_list(int exported_only);

void expand_reset(void);
int expand(const char *raw, char **out, int max, int flags);
int glob_match(const char *pat, const char *s);

const char *builtin_name(int i);
void job_reap(void);
int run_line(const char *line);

int edit_line(const char *prompt, char *line, size_t cap);
void history_add(const char *line);

#endif
