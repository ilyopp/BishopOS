#ifndef _REGEX_H
#define _REGEX_H

#define RX_EXTENDED 1
#define RX_ICASE    2
#define RX_LONGEST  4
#define RX_WORD     8
#define RX_LINE     16

struct regex;

struct regex *rx_compile(const char *pattern, int flags);
int rx_exec(const struct regex *re, const char *s);
int rx_groups(const struct regex *re);
int rx_match(const struct regex *re, const char *line, const char *from, const char **sub);
int rx_search(const struct regex *re, const char *line, const char *from, int flags, const char **start, const char **end);
void rx_free(struct regex *re);

#endif
