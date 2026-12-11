#include <stdio.h>
#include <string.h>
#include "bsh.h"

#define VAR_MAX 256
#define VAR_LEN 1024

static char vars[VAR_MAX][VAR_LEN];
static char used[VAR_MAX];
static char exported[VAR_MAX];
static char *env[VAR_MAX + 1];

int var_name_len(const char *s)
{
	int n = 0;
	if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_'))
		return 0;
	while ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') ||
	       (s[n] >= '0' && s[n] <= '9') || s[n] == '_')
		n++;
	return n;
}

static int find(const char *name, size_t len)
{
	int i;
	for (i = 0; i < VAR_MAX; i++)
		if (used[i] && !strncmp(vars[i], name, len) && vars[i][len] == '=')
			return i;
	return -1;
}

const char *var_get(const char *name, size_t len)
{
	int i = find(name, len);
	return i < 0 ? NULL : vars[i] + len + 1;
}

int var_set(const char *name, size_t len, const char *value, int export)
{
	size_t vlen = strlen(value);
	int i = find(name, len);

	if (len + vlen + 2 > VAR_LEN)
		return -1;
	if (i < 0) {
		for (i = 0; i < VAR_MAX && used[i]; i++)
			;
		if (i == VAR_MAX)
			return -1;
		used[i] = 1;
		exported[i] = 0;
	}
	memcpy(vars[i], name, len);
	vars[i][len] = '=';
	memcpy(vars[i] + len + 1, value, vlen + 1);
	if (export)
		exported[i] = 1;
	return 0;
}

int var_export(const char *name, size_t len)
{
	int i = find(name, len);
	if (i < 0)
		return var_set(name, len, "", 1);
	exported[i] = 1;
	return 0;
}

void var_unset(const char *name, size_t len)
{
	int i = find(name, len);
	if (i >= 0)
		used[i] = 0;
}

void var_init(char **e)
{
	int n;
	for (; e && *e; e++) {
		n = var_name_len(*e);
		if (n && (*e)[n] == '=' && var_set(*e, n, *e + n + 1, 1) < 0)
			dprintf(2, "bsh: environment variable too long or too many: dropped\n");
	}
}

char **var_environ(void)
{
	int i, n = 0;
	for (i = 0; i < VAR_MAX; i++)
		if (used[i] && exported[i])
			env[n++] = vars[i];
	env[n] = NULL;
	return env;
}

void var_list(int exported_only)
{
	int i;
	for (i = 0; i < VAR_MAX; i++)
		if (used[i] && (exported[i] || !exported_only))
			printf("%s%s\n", exported_only ? "export " : "", vars[i]);
}
