#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

static char **cmd, *replace;
static int ncmd, maxargs, maxlines, trace, noempty, status, nul;
static int delim = -1;

static char *subst(const char *arg, const char *with)
{
	size_t rl = strlen(replace), wl = strlen(with), l = strlen(arg) + 1;
	const char *p;
	char *out, *o;
	for (p = arg; (p = strstr(p, replace)); p += rl)
		l += wl;
	if (!(o = out = malloc(l))) {
		perror("xargs");
		exit(1);
	}
	for (p = arg; *p;)
		if (!strncmp(p, replace, rl)) {
			memcpy(o, with, wl);
			o += wl;
			p += rl;
		} else
			*o++ = *p++;
	*o = 0;
	return out;
}

static void run(char **items, int n)
{
	char **argv = malloc((ncmd + n + 1) * sizeof *argv);
	int k = 0, i, st;
	pid_t pid;
	if (!argv) {
		perror("xargs");
		exit(1);
	}
	for (i = 0; i < ncmd; i++)
		argv[k++] = replace ? subst(cmd[i], n ? items[0] : "") : cmd[i];
	if (!replace)
		for (i = 0; i < n; i++)
			argv[k++] = items[i];
	argv[k] = NULL;
	if (trace) {
		for (i = 0; i < k; i++)
			fprintf(stderr, "%s%s", i ? " " : "", argv[i]);
		fputc('\n', stderr);
	}
	fflush(stdout);
	if ((pid = fork()) < 0) {
		perror("xargs: fork");
		exit(1);
	}
	if (!pid) {
		execvp(argv[0], argv);
		fprintf(stderr, "xargs: %s: %s\n", argv[0], strerror(errno));
		_exit(errno == ENOENT ? 127 : 126);
	}
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	if (replace)
		for (i = 0; i < ncmd; i++)
			free(argv[i]);
	free(argv);
	if (WIFEXITED(st) && WEXITSTATUS(st) == 255) {
		fprintf(stderr, "xargs: %s: exited with status 255; aborting\n", cmd[0]);
		exit(124);
	}
	if (WIFSIGNALED(st)) {
		fprintf(stderr, "xargs: %s: terminated by signal %d\n", cmd[0], WTERMSIG(st));
		exit(125);
	}
	if (WIFEXITED(st) && WEXITSTATUS(st) >= 126)
		exit(WEXITSTATUS(st));
	if (!WIFEXITED(st) || WEXITSTATUS(st))
		status = 123;
}

static char *word(int *eol)
{
	static char *buf;
	static size_t cap;
	size_t n = 0;
	int c, quote = 0, any = 0;
	*eol = 0;
	for (;;) {
		c = getchar();
		if (c == EOF) {
			if (quote) {
				fprintf(stderr, "xargs: unmatched %s quote\n", quote == '"' ? "double" : "single");
				exit(1);
			}
			if (!any)
				return NULL;
			break;
		}
		if (n + 2 > cap && !(buf = realloc(buf, cap = cap * 2 + 256))) {
			perror("xargs");
			exit(1);
		}
		if (delim >= 0) {
			if (c == delim) {
				*eol = 1;
				break;
			}
			buf[n++] = c;
			any = 1;
			continue;
		}
		if (quote) {
			if (c == quote)
				quote = 0;
			else
				buf[n++] = c;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\n') {
			if (c == '\n')
				*eol = 1;
			if (any)
				break;
			continue;
		}
		any = 1;
		if (c == '\'' || c == '"')
			quote = c;
		else if (c == '\\') {
			c = getchar();
			if (c != EOF)
				buf[n++] = c;
		} else
			buf[n++] = c;
	}
	buf[n] = 0;
	return strdup(buf);
}

int main(int argc, char **argv)
{
	static char *def[] = { "echo", NULL };
	char **items = NULL, *w;
	int c, n = 0, cap = 0, lines = 0, eol, ran = 0, i;
	size_t bytes = 0;
	while ((c = getopt(argc, argv, "+0d:n:L:I:i::trp")) != -1)
		switch (c) {
		case '0': delim = 0; nul = 1; break;
		case 'd':
			delim = optarg[0] == '\\' && optarg[1] == 'n' ? '\n' : optarg[0] == '\\' && optarg[1] == 't' ? '\t' : optarg[0];
			break;
		case 'n': maxargs = atoi(optarg); break;
		case 'L': maxlines = atoi(optarg); break;
		case 'I': replace = optarg; maxlines = 1; break;
		case 'i': replace = optarg ? optarg : "{}"; maxlines = 1; break;
		case 't': trace = 1; break;
		case 'r': noempty = 1; break;
		default:
			fprintf(stderr, "usage: xargs [-0] [-d C] [-n N] [-L N] [-I STR] [-t] [-r] [COMMAND [ARG...]]\n");
			return 1;
		}
	cmd = optind < argc ? argv + optind : def;
	ncmd = optind < argc ? argc - optind : 1;
	if (replace && delim < 0)
		delim = '\n';
	while ((w = word(&eol))) {
		if (n == cap && !(items = realloc(items, (cap = cap * 2 + 64) * sizeof *items))) {
			perror("xargs");
			return 1;
		}
		items[n++] = w;
		bytes += strlen(w) + 1;
		if (eol)
			lines++;
		if ((maxargs && n >= maxargs) || (maxlines && lines >= maxlines) || bytes > 120000) {
			run(items, n);
			ran = 1;
			for (i = 0; i < n; i++)
				free(items[i]);
			n = lines = 0;
			bytes = 0;
		}
	}
	if (n || (!ran && !noempty && !replace))
		run(items, n);
	for (i = 0; i < n; i++)
		free(items[i]);
	free(items);
	return status;
}
