#ifndef _REGEX_H
#define _REGEX_H

#define RX_EXTENDED 1
#define RX_ICASE    2

struct regex;

struct regex *rx_compile(const char *pattern, int flags);
int rx_exec(const struct regex *re, const char *s);
void rx_free(struct regex *re);

#endif
