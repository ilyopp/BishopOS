#ifndef _ACCOUNT_H
#define _ACCOUNT_H

#include <stddef.h>
#include <pwd.h>

int account_lock(void);
int account_put(const char *path, const char *name, const char *line);
int account_ask(const char *prompt, char *buf, size_t n);
int account_check(const char *user, const char *pass);
int account_open(const char *user);
char *account_hash(const char *pass);
int account_name_ok(const char *name);
int account_become(const struct passwd *pw);
void account_sane(void);

#endif
