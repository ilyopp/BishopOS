#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "bsh.h"

#define NSIG_MAX 65

struct alias {
	char *name;
	char *value;
};

static const char *const signames[] = {
	"EXIT", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1",
	"SEGV", "USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP",
	"TTIN", "TTOU", "URG", "XCPU", "XFSZ", "VTALRM", "PROF", "WINCH", "IO", "PWR", "SYS",
};

static struct alias *aliases;
static int naliases;
static char *traps[TRAP_MAX];
static char *inherited[TRAP_MAX];
static char running[TRAP_MAX];
static volatile int pending[NSIG_MAX];
static volatile int any_pending;
static int in_trap;
static int shell_handlers;
static time_t start_time;

static int usage(const char *name, const char *msg)
{
	sherr("%s: %s\n", name, msg);
	return 2;
}

static int bad_ident(const char *name, const char *s)
{
	sherr("%s: `%s': not a valid identifier\n", name, s);
	return 1;
}

int read_file(const char *path, char **out)
{
	struct sbuf b = { 0 };
	char buf[4096];
	ssize_t r;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	for (;;) {
		r = read(fd, buf, sizeof buf);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0) {
			close(fd);
			free(b.s);
			return -1;
		}
		if (!r)
			break;
		sb_put(&b, buf, r);
	}
	close(fd);
	*out = sb_take(&b);
	return 0;
}

static const char *const pseudo[] = { "DEBUG", "ERR", "RETURN" };

static int signum(const char *s)
{
	int i;
	if (*s >= '0' && *s <= '9') {
		i = atoi(s);
		return i < NSIG_MAX ? i : -1;
	}
	for (i = 0; i < 3; i++)
		if (!strcasecmp(pseudo[i], s))
			return TRAP_DEBUG + i;
	if (!strncasecmp(s, "SIG", 3))
		s += 3;
	for (i = 0; i < (int)(sizeof signames / sizeof *signames); i++)
		if (!strcasecmp(signames[i], s))
			return i;
	return -1;
}

static const char *signame(int n)
{
	static char buf[16];
	if (n >= TRAP_DEBUG && n < TRAP_MAX)
		return pseudo[n - TRAP_DEBUG];
	if (n >= 0 && n < (int)(sizeof signames / sizeof *signames))
		return signames[n];
	snprintf(buf, sizeof buf, "%d", n);
	return buf;
}

static void on_sigint(int sig)
{
	(void)sig;
	sigint = 1;
}

static void on_trap(int sig)
{
	if (sig > 0 && sig < NSIG_MAX) {
		pending[sig] = 1;
		any_pending = 1;
	}
	if (sig == SIGINT)
		sigint = 1;
}

static void set_handler(int sig, sighandler_t h, int restart)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = h;
	sa.sa_flags = restart ? SA_RESTART : 0;
	sigaction(sig, &sa, NULL);
}

static void default_handler(int sig)
{
	if (shell_handlers && sig == SIGINT)
		set_handler(SIGINT, on_sigint, 0);
	else if (shell_handlers && (sig == SIGQUIT || sig == SIGTERM))
		set_handler(sig, SIG_IGN, 0);
	else
		set_handler(sig, SIG_DFL, 0);
}

void builtins_init(void)
{
	start_time = time(NULL);
}

void signals_init(void)
{
	shell_handlers = 1;
	default_handler(SIGINT);
	default_handler(SIGQUIT);
	default_handler(SIGTERM);
}

void trap_reset_child(void)
{
	int i;
	if (shell_handlers) {
		set_handler(SIGINT, SIG_DFL, 0);
		set_handler(SIGQUIT, SIG_DFL, 0);
		set_handler(SIGTERM, SIG_DFL, 0);
		shell_handlers = 0;
	}
	for (i = 0; i < TRAP_MAX; i++) {
		if (i < NSIG_MAX)
			pending[i] = 0;
		if (!traps[i] || (!*traps[i] && i) || (i == TRAP_ERR && opt_errtrace) ||
		    ((i == TRAP_DEBUG || i == TRAP_RETURN) && opt_functrace))
			continue;
		if (i && i < NSIG_MAX)
			set_handler(i, SIG_DFL, 0);
		free(inherited[i]);
		inherited[i] = traps[i];
		traps[i] = NULL;
	}
	any_pending = 0;
}

void trap_run(int sig)
{
	char *text;
	int st = status, line = err_line, cond = in_cond, sub = cmdsub_status, failed = exp_failed, *pv, pn;
	if (!traps[sig] || !*traps[sig] || running[sig])
		return;
	text = xstrdup(traps[sig]);
	pn = pipe_copy(&pv);
	running[sig] = 1;
	in_cond = 0;
	trace_level++;
	run_source(text, NULL);
	trace_level--;
	in_cond = cond;
	running[sig] = 0;
	pipe_status(pv, pn);
	free(pv);
	free(text);
	status = st;
	err_line = line;
	cmdsub_status = sub;
	exp_failed = failed;
}

void trap_enter(char **sv)
{
	int i;
	for (i = 0; i < 3; i++) {
		sv[i] = NULL;
		if (TRAP_DEBUG + i == TRAP_ERR ? opt_errtrace : opt_functrace)
			continue;
		sv[i] = traps[TRAP_DEBUG + i];
		traps[TRAP_DEBUG + i] = NULL;
	}
}

void trap_leave(char **sv)
{
	int i;
	for (i = 0; i < 3; i++) {
		if (!sv[i])
			continue;
		if (traps[TRAP_DEBUG + i])
			free(sv[i]);
		else
			traps[TRAP_DEBUG + i] = sv[i];
	}
}

int trap_pending(void)
{
	int i;
	for (i = 1; any_pending && !in_trap && i < NSIG_MAX; i++)
		if (pending[i] && traps[i] && *traps[i])
			return i;
	return 0;
}

void trap_restart(int on)
{
	int i;
	for (i = 1; i < NSIG_MAX; i++)
		if (traps[i] && *traps[i] && i != SIGINT && i != SIGCHLD)
			set_handler(i, on_trap, on);
}

void trap_check(void)
{
	int i;
	if (!any_pending || in_trap)
		return;
	any_pending = 0;
	for (i = 1; i < NSIG_MAX; i++) {
		if (!pending[i])
			continue;
		pending[i] = 0;
		if (!traps[i] || !*traps[i])
			continue;
		if (i == SIGINT)
			sigint = 0;
		in_trap = 1;
		trap_run(i);
		in_trap = 0;
	}
}

void trap_exit(void)
{
	char *t = traps[0];
	if (!t)
		return;
	traps[0] = NULL;
	run_source(t, NULL);
	free(t);
}

static void trap_print(int i)
{
	const char *t = traps[i] ? traps[i] : inherited[i];
	char *q;
	if (!t)
		return;
	q = full_quote(t);
	printf("trap -- %s %s%s\n", q, i && i < (int)(sizeof signames / sizeof *signames) ? "SIG" : "", signame(i));
	free(q);
}

static int b_trap(int argc, char **argv)
{
	int i = 1, j, sig, st = 0;
	const char *action;

	if (argc > 1 && !strcmp(argv[1], "--"))
		i++;
	if (argc > 1 && !strcmp(argv[1], "-l")) {
		for (j = 1; j < (int)(sizeof signames / sizeof *signames); j++)
			printf("%2d) SIG%s\n", j, signames[j]);
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "-p")) {
		for (i = 2; i < argc; i++) {
			if ((sig = signum(argv[i])) < 0) {
				sherr("trap: %s: invalid signal specification\n", argv[i]);
				st = 1;
			} else {
				trap_print(sig);
			}
		}
		return st;
	}
	if (i >= argc || !strcmp(argv[1], "-p")) {
		for (j = 0; j < TRAP_MAX; j++)
			trap_print(j);
		return 0;
	}
	for (j = 0; j < TRAP_MAX; j++) {
		free(inherited[j]);
		inherited[j] = NULL;
	}
	action = argv[i];
	if (i + 1 == argc || (signum(action) >= 0 && *action >= '0' && *action <= '9'))
		action = "-";
	else
		i++;
	for (; i < argc; i++) {
		sig = signum(argv[i]);
		if (sig < 0 || sig == SIGKILL || sig == SIGSTOP) {
			sherr("trap: %s: invalid signal specification\n", argv[i]);
			st = 1;
			continue;
		}
		free(traps[sig]);
		traps[sig] = NULL;
		if (!strcmp(action, "-")) {
			if (sig && sig < NSIG_MAX)
				default_handler(sig);
			continue;
		}
		traps[sig] = xstrdup(action);
		if (sig && sig < NSIG_MAX)
			set_handler(sig, *action ? on_trap : SIG_IGN, sig != SIGINT);
	}
	return st;
}

const char *alias_name(int i)
{
	return i < naliases ? aliases[i].name : NULL;
}

const char *signal_name(int i)
{
	return i < (int)(sizeof signames / sizeof *signames) ? signames[i] : NULL;
}

const char *alias_get(const char *name)
{
	int i;
	if (!shopts[SO_ALIASES] && !opt_posix)
		return NULL;
	for (i = 0; i < naliases; i++)
		if (!strcmp(aliases[i].name, name))
			return aliases[i].value;
	return NULL;
}

static void alias_print(int i)
{
	char *q = single_quote(aliases[i].value);
	printf("alias %s=%s\n", aliases[i].name, q);
	free(q);
}

static int b_alias(int argc, char **argv)
{
	int i, j, st = 0;
	char *eq;
	if (argc < 2 || (argc == 2 && !strcmp(argv[1], "-p"))) {
		for (i = 0; i < naliases; i++)
			alias_print(i);
		return 0;
	}
	for (i = 1; i < argc; i++) {
		eq = strchr(argv[i], '=');
		if (!eq) {
			for (j = 0; j < naliases && strcmp(aliases[j].name, argv[i]); j++)
				;
			if (j < naliases) {
				alias_print(j);
			} else {
				sherr("alias: %s: not found\n", argv[i]);
				st = 1;
			}
			continue;
		}
		*eq = 0;
		for (j = 0; j < naliases && strcmp(aliases[j].name, argv[i]); j++)
			;
		if (j == naliases) {
			aliases = xrealloc(aliases, (naliases + 1) * sizeof *aliases);
			for (; j > 0 && strcmp(aliases[j - 1].name, argv[i]) > 0; j--)
				aliases[j] = aliases[j - 1];
			aliases[j].name = xstrdup(argv[i]);
			naliases++;
		} else {
			free(aliases[j].value);
		}
		aliases[j].value = xstrdup(eq + 1);
		*eq = '=';
	}
	return st;
}

static int b_unalias(int argc, char **argv)
{
	int i, j, st = 0;
	if (argc > 1 && !strcmp(argv[1], "-a")) {
		for (j = 0; j < naliases; j++) {
			free(aliases[j].name);
			free(aliases[j].value);
		}
		naliases = 0;
		return 0;
	}
	for (i = 1; i < argc; i++) {
		for (j = 0; j < naliases && strcmp(aliases[j].name, argv[i]); j++)
			;
		if (j == naliases) {
			sherr("unalias: %s: not found\n", argv[i]);
			st = 1;
			continue;
		}
		free(aliases[j].name);
		free(aliases[j].value);
		memmove(&aliases[j], &aliases[j + 1], (--naliases - j) * sizeof *aliases);
	}
	return st;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int escapes(struct sbuf *o, const char *s, int echo_style)
{
	int c, v, i;
	for (; *s; s++) {
		if (*s != '\\' || !s[1]) {
			sb_putc(o, *s);
			continue;
		}
		c = *++s;
		switch (c) {
		case 'a': sb_putc(o, 7); break;
		case 'b': sb_putc(o, 8); break;
		case 'e':
		case 'E': sb_putc(o, 27); break;
		case 'f': sb_putc(o, 12); break;
		case 'n': sb_putc(o, '\n'); break;
		case 'r': sb_putc(o, '\r'); break;
		case 't': sb_putc(o, '\t'); break;
		case 'v': sb_putc(o, 11); break;
		case '\\': sb_putc(o, '\\'); break;
		case 'c': return 1;
		case 'x':
			for (v = 0, i = 0; i < 2 && hexval(s[1]) >= 0; i++)
				v = v * 16 + hexval(*++s);
			if (i)
				sb_putc(o, v);
			else
				sb_puts(o, "\\x");
			break;
		default:
			if (c >= '0' && c <= '7') {
				v = 0;
				i = 0;
				if (echo_style && c == '0') {
					c = s[1];
					if (c >= '0' && c <= '7')
						s++;
					else {
						sb_putc(o, 0);
						break;
					}
				}
				for (v = *s - '0', i = 1; i < 3 && s[1] >= '0' && s[1] <= '7'; i++)
					v = v * 8 + *++s - '0';
				sb_putc(o, v);
			} else if (!echo_style && (c == '"' || c == '\'' || c == '?')) {
				sb_putc(o, c);
			} else {
				sb_putc(o, '\\');
				sb_putc(o, c);
			}
		}
	}
	return 0;
}

static char *backslash_quote(const char *s)
{
	struct sbuf b = { 0 };
	const char *p;
	if (!*s)
		return xstrdup("''");
	if (has_ctrl(s))
		return ansi_quote(s);
	for (p = s; *p; p++) {
		if (strchr(" !\"#$&'()*,;<>?[\\]^`{|}", *p) || (p == s && *p == '~'))
			sb_putc(&b, '\\');
		sb_putc(&b, *p);
	}
	return sb_take(&b);
}

static int flush_out(struct sbuf *b, const char *who)
{
	int r = b->len ? write_all(1, b->s, b->len) : 0;
	free(b->s);
	if (r < 0) {
		if (errno != EPIPE)
			sherr("%s: write error: %s\n", who, strerror(errno));
		return 1;
	}
	return 0;
}

static int b_echo(int argc, char **argv)
{
	struct sbuf o = { 0 };
	int i = 1, nl = 1, esc = shopts[SO_XPGECHO], j, ok;

	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		for (j = 1, ok = 1; argv[i][j]; j++)
			if (!strchr("neE", argv[i][j]))
				ok = 0;
		if (!ok)
			break;
		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'n')
				nl = 0;
			else
				esc = argv[i][j] == 'e';
		}
	}
	for (; i < argc; i++) {
		if (esc) {
			if (escapes(&o, argv[i], 1)) {
				nl = 0;
				break;
			}
		} else {
			sb_puts(&o, argv[i]);
		}
		if (i + 1 < argc)
			sb_putc(&o, ' ');
	}
	if (nl)
		sb_putc(&o, '\n');
	return flush_out(&o, "echo");
}

static long to_num(const char *s, int *err)
{
	const char *p = s;
	long v = 0;
	int neg = 0, base = 10, d;

	if (*p == '\'' || *p == '"')
		return (unsigned char)p[1];
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '-' || *p == '+')
		neg = *p++ == '-';
	if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) {
		base = 16;
		p += 2;
	} else if (*p == '0') {
		base = 8;
	}
	if (!*p && p != s && base == 10) {
		sherr("printf: %s: invalid number\n", s);
		*err = 1;
		return 0;
	}
	for (; *p; p++) {
		d = hexval(*p);
		if (d < 0 || d >= base)
			break;
		v = v * base + d;
	}
	if (*p) {
		sherr("printf: %s: invalid number\n", s);
		*err = 1;
	}
	return neg ? -v : v;
}

static void pad_out(struct sbuf *o, const char *s, size_t len, int width, int left, char fill)
{
	int n = width > (int)len ? width - (int)len : 0;
	if (!left)
		while (n--)
			sb_putc(o, fill);
	sb_put(o, s, len);
	if (left)
		while (n-- > 0)
			sb_putc(o, ' ');
}

static void fmt_num(struct sbuf *o, char conv, const char *flags, int width, int prec, long v)
{
	char digits[72], out[160];
	const char *prefix = "";
	unsigned long u;
	int n = 0, len = 0, base = 10, neg = 0, i, zeros;
	const char *set = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";

	if (conv == 'd' || conv == 'i') {
		neg = v < 0;
		u = neg ? -(unsigned long)v : (unsigned long)v;
	} else {
		u = (unsigned long)v;
		base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X') ? 16 : 10;
	}
	do {
		digits[n++] = set[u % base];
		u /= base;
	} while (u);
	if (prec == 0 && v == 0)
		n = 0;
	if (neg)
		prefix = "-";
	else if ((conv == 'd' || conv == 'i') && strchr(flags, '+'))
		prefix = "+";
	else if ((conv == 'd' || conv == 'i') && strchr(flags, ' '))
		prefix = " ";
	else if (strchr(flags, '#') && conv == 'o')
		prefix = "0";
	else if (strchr(flags, '#') && v && (conv == 'x' || conv == 'X'))
		prefix = conv == 'x' ? "0x" : "0X";
	zeros = prec > n ? prec - n : 0;
	if (prec < 0 && strchr(flags, '0') && !strchr(flags, '-') && width > (int)strlen(prefix) + n)
		zeros = width - (int)strlen(prefix) - n;
	len = snprintf(out, sizeof out, "%s", prefix);
	for (i = 0; i < zeros && len < (int)sizeof out - 1; i++)
		out[len++] = '0';
	while (n && len < (int)sizeof out - 1)
		out[len++] = digits[--n];
	pad_out(o, out, len, width, strchr(flags, '-') != NULL, ' ');
}

static int b_printf(int argc, char **argv)
{
	struct sbuf o = { 0 }, tmp = { 0 };
	const char *f, *arg;
	char flags[8], *q;
	int ai = 2, used, width, prec, nf, err = 0, stop = 0;
	size_t len;
	const char *into = NULL;

	if (argc > 2 && !strcmp(argv[1], "-v")) {
		into = argv[2];
		argv += 2;
		argc -= 2;
	}
	if (argc > 1 && !strcmp(argv[1], "--")) {
		argv++;
		argc--;
	}
	if (argc < 2)
		return usage("printf", "usage: printf format [arguments]");
	do {
		used = 0;
		for (f = argv[1]; *f && !stop; f++) {
			if (*f == '\\') {
				char esc[5] = { 0 };
				int k = 0;
				esc[k++] = *f++;
				if (*f >= '0' && *f <= '7') {
					while (k < 4 && *f >= '0' && *f <= '7')
						esc[k++] = *f++;
				} else if (*f == 'x') {
					esc[k++] = *f++;
					while (k < 4 && hexval(*f) >= 0)
						esc[k++] = *f++;
				} else if (*f) {
					esc[k++] = *f++;
				}
				f--;
				if (escapes(&o, esc, 0))
					stop = 2;
				continue;
			}
			if (*f != '%') {
				sb_putc(&o, *f);
				continue;
			}
			if (*++f == '%') {
				sb_putc(&o, '%');
				continue;
			}
			nf = 0;
			while (*f && strchr("-+ #0", *f) && nf < 7)
				flags[nf++] = *f++;
			flags[nf] = 0;
			width = 0;
			if (*f == '*') {
				width = ai < argc ? (int)to_num(argv[ai++], &err) : 0;
				used = 1;
				f++;
			}
			while (*f >= '0' && *f <= '9')
				width = width * 10 + *f++ - '0';
			prec = -1;
			if (*f == '.') {
				prec = 0;
				if (*++f == '*') {
					prec = ai < argc ? (int)to_num(argv[ai++], &err) : 0;
					used = 1;
					f++;
				}
				while (*f >= '0' && *f <= '9')
					prec = prec * 10 + *f++ - '0';
			}
			while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j')
				f++;
			if (*f == '(' && (q = strstr(f, ")T"))) {
				char *tf = xstrndup(f + 1, q - f - 1), out[512];
				long when = ai < argc ? to_num(argv[ai++], &err) : -1;
				time_t tt = when == -1 ? time(NULL) : when == -2 ? start_time : when;
				if (var_get("TZ"))
					setenv("TZ", var_get("TZ"), 1);
				else
					unsetenv("TZ");
				tzset();
				len = strftime(out, sizeof out, *tf ? tf : "%X", localtime(&tt));
				if (prec >= 0 && (size_t)prec < len)
					len = prec;
				pad_out(&o, out, len, width, strchr(flags, '-') != NULL, ' ');
				free(tf);
				used = 1;
				f = q + 1;
				continue;
			}
			if (!*f) {
				sherr("printf: missing format character\n");
				err = 1;
				break;
			}
			arg = ai < argc ? argv[ai] : NULL;
			if (arg) {
				ai++;
				used = 1;
			}
			switch (*f) {
			case 's':
			case 'q':
			case 'b':
				if (!arg)
					arg = "";
				tmp.len = 0;
				if (*f == 'q') {
					q = backslash_quote(arg);
					sb_puts(&tmp, q);
					free(q);
				} else if (*f == 'b') {
					if (escapes(&tmp, arg, 1))
						stop = 1;
				} else {
					sb_puts(&tmp, arg);
				}
				len = tmp.len;
				if (prec >= 0 && (size_t)prec < len)
					len = prec;
				pad_out(&o, tmp.s ? tmp.s : "", len, width, strchr(flags, '-') != NULL, ' ');
				break;
			case 'c':
				pad_out(&o, arg ? arg : "", arg && *arg ? 1 : 0, width, strchr(flags, '-') != NULL, ' ');
				break;
			case 'd':
			case 'i':
			case 'u':
			case 'o':
			case 'x':
			case 'X':
				fmt_num(&o, *f, flags, width, prec, arg ? to_num(arg, &err) : 0);
				break;
			case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
				fmt_float(&o, *f, flags, width, prec, arg, &err);
				break;
			default:
				sherr("printf: `%c': invalid format character\n", *f);
				err = 1;
				stop = 1;
			}
		}
	} while (!stop && !err && used && ai < argc);
	free(tmp.s);
	if (into) {
		int r = var_set(into, o.s ? o.s : "", 0);
		free(o.s);
		return r < 0 || err;
	}
	return flush_out(&o, "printf") || err;
}

static int b_colon(int argc, char **argv)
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

static int parse_int(const char *s, long *out)
{
	const char *p = s;
	long v = 0;
	int neg = 0;
	if (*p == '-' || *p == '+')
		neg = *p++ == '-';
	if (!*p)
		return -1;
	for (; *p; p++) {
		if (*p < '0' || *p > '9')
			return -1;
		v = v * 10 + *p - '0';
	}
	*out = neg ? -v : v;
	return 0;
}

static int b_exit(int argc, char **argv)
{
	long v = status;
	if (interactive && getpid() == shell_pid)
		dprintf(2, "exit\n");
	if (getpid() == shell_pid && exit_blocked())
		return 1;
	if (argc > 1 && parse_int(argv[1], &v) < 0) {
		sherr("exit: %s: numeric argument required\n", argv[1]);
		v = 2;
	} else if (argc > 2) {
		sherr("exit: too many arguments\n");
		return 1;
	}
	shell_exit(v & 255);
}

static int b_return(int argc, char **argv)
{
	long v = status;
	if (!func_depth && !source_depth) {
		sherr("return: can only `return' from a function or sourced script\n");
		return 1;
	}
	if (argc > 1 && parse_int(argv[1], &v) < 0) {
		sherr("return: %s: numeric argument required\n", argv[1]);
		v = 2;
	}
	returning = 1;
	return v & 255;
}

static int loop_ctl(int argc, char **argv, int *which)
{
	long n = 1;
	if (argc > 1 && (parse_int(argv[1], &n) < 0 || n < 1)) {
		sherr("%s: %s: loop count out of range\n", argv[0], argv[1]);
		return 1;
	}
	if (!loop_depth) {
		sherr("%s: only meaningful in a `for', `while', or `until' loop\n", argv[0]);
		return 0;
	}
	*which = n > loop_depth ? loop_depth : n;
	return 0;
}

static int b_break(int argc, char **argv)
{
	return loop_ctl(argc, argv, &brk);
}

static int b_continue(int argc, char **argv)
{
	return loop_ctl(argc, argv, &cont);
}

static int b_shift(int argc, char **argv)
{
	long n = 1;
	if (argc > 1 && (parse_int(argv[1], &n) < 0 || n < 0)) {
		sherr("shift: %s: numeric argument required\n", argv[1]);
		return 1;
	}
	if (n > pos_n) {
		if (shopts[SO_SHIFT])
			sherr("shift: %ld: shift count out of range\n", n);
		return 1;
	}
	pos_shift(n);
	return 0;
}

static int b_set(int argc, char **argv)
{
	int i, on;
	const char *p;

	if (argc == 1) {
		var_list(0);
		return 0;
	}
	for (i = 1; i < argc; i++) {
		p = argv[i];
		if (!strcmp(p, "--")) {
			i++;
			pos_set(argc - i, argv + i);
			return 0;
		}
		if (!strcmp(p, "-")) {
			opt_xtrace = 0;
			i++;
			if (i < argc)
				pos_set(argc - i, argv + i);
			return 0;
		}
		if ((*p != '-' && *p != '+') || !p[1])
			break;
		on = *p == '-';
		for (p++; *p; p++) {
			if (*p == 'o') {
				if (i + 1 >= argc) {
					option_list(!on);
					return 0;
				}
				if (option_set("set", argv[++i], on))
					return 2;
			} else if (option_letter(*p, on) < 0) {
				sherr("set: %c%c: invalid option\n", on ? '-' : '+', *p);
				return 2;
			}
		}
	}
	if (i < argc)
		pos_set(argc - i, argv + i);
	return 0;
}

static int b_unset(int argc, char **argv)
{
	int i = 1, mode = 0, st = 0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-f"))
			mode = 1;
		else if (!strcmp(argv[i], "-v"))
			mode = 2;
		else if (!strcmp(argv[i], "-n"))
			mode = 3;
		else if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
	}
	for (; i < argc; i++) {
		if (mode == 1) {
			func_unset(argv[i]);
			continue;
		}
		if (mode == 3 && var_ref(argv[i])) {
			var_drop_ref(argv[i], 1);
			continue;
		}
		if (strchr(argv[i], '[')) {
			char *n, *sub;
			if (ref_split(argv[i], &n, &sub) < 0) {
				st = bad_ident("unset", argv[i]);
				continue;
			}
			free(n);
			free(sub);
			if (ref_unset(argv[i]) < 0)
				st = 1;
			continue;
		}
		if (!is_name(argv[i])) {
			st = bad_ident("unset", argv[i]);
			continue;
		}
		if (!mode && !var_is_set(argv[i]) && func_get(argv[i])) {
			func_unset(argv[i]);
			continue;
		}
		if (var_unset(argv[i]) < 0)
			st = 1;
	}
	return st;
}

struct attrs {
	int export, ro, local, kind, integer, casing, ref;
};

static int make_ref(const char *who, const char *name, const char *target, int local, int ro)
{
	char *base, *sub;
	if (!target) {
		target = var_ref(name) ? NULL : var_get(name);
		if (!target)
			return var_set_ref(name, NULL, ro);
	}
	if (*target) {
		if (ref_split(target, &base, &sub) < 0) {
			sherr("%s: `%s': invalid variable name for name reference\n", who, target);
			return -1;
		}
		free(base);
		free(sub);
	}
	if (!strcmp(name, target)) {
		if (!local) {
			sherr("%s: %s: nameref variable self references not allowed\n", who, name);
			return -1;
		}
		sherr("%s: warning: %s: circular name reference\n", who, name);
	}
	return var_set_ref(name, target, ro);
}

static int declare_one(const char *who, char *arg, const struct attrs *at)
{
	int export = at->export, ro = at->ro, local = at->local, kind = at->kind, integer = at->integer;
	int ex, rdonly, in;
	char *eq, *name, *target;
	int app = 0, r = 0, compound = 0, n, depth = 0;

	if (*arg == '\001') {
		compound = 1;
		arg++;
	}
	n = name_len(arg);
	if (n && arg[n] == '[') {
		for (n++; arg[n]; n++) {
			if (arg[n] == '[')
				depth++;
			else if (arg[n] == ']' && depth-- == 0)
				break;
		}
		if (arg[n])
			n++;
	}
	eq = arg[n] == '=' ? arg + n : (arg[n] == '+' && arg[n + 1] == '=') ? arg + n + 1 : NULL;
	if (!n || (!eq && arg[n])) {
		r = bad_ident(who, arg);
		return r;
	}
	app = eq && eq[-1] == '+';
	target = xstrndup(arg, n);
	name = xstrndup(arg, name_len(arg));
	if (local && !local_declared(name) && var_flags(name, &ex, &rdonly, &in) >= 0 && rdonly) {
		sherr("%s: %s: readonly variable\n", who, name);
		free(name);
		free(target);
		return 1;
	}
	if (local)
		local_declare(name, compound && !app ? 1 : 2);
	if (at->ref) {
		if (at->ref < 0)
			var_drop_ref(name, 0);
		else
			r = make_ref(who, name, eq ? eq + 1 : NULL, local, ro);
		free(name);
		free(target);
		return r < 0;
	}
	if (integer)
		var_set_attr(name, 'i', integer > 0);
	if (at->casing)
		var_set_attr(name, at->casing < 0 ? -at->casing : at->casing, at->casing > 0);
	if (kind && arr_kind(name) > 0 && arr_kind(name) != kind && (!eq || !compound || app)) {
		sherr("%s: %s: cannot convert %s to %s array\n", who, name, kind == 1 ? "associative" : "indexed",
			kind == 1 ? "indexed" : "associative");
		r = -1;
	} else if (kind && arr_kind(name) != kind && (!eq || !compound || app) && arr_make(name, kind) < 0) {
		r = -1;
	}
	if (!r && eq) {
		if (compound && !strchr(target, '[')) {
			if (kind && arr_kind(name) != kind && !app) {
				r = arr_clear(name, kind);
				if (r < 0 && arr_kind(name) > 0)
					abort_line = 1;
			}
			if (!r)
				r = expand_array_list(name, eq + 1, app);
		} else {
			r = ref_set(target, eq + 1, app);
		}
	} else if (!r && !kind && !local && !ro && !export && !var_declared(name)) {
		var_set_attr(name, 'l', 0);
	}
	if (r == 0 && export)
		var_export(name, export == 1);
	if (r == 0 && ro)
		var_readonly(name);
	free(name);
	free(target);
	return r < 0 ? 1 : 0;
}

static int b_declare(int argc, char **argv)
{
	int i, export = 0, ro = 0, global = 0, funcs = 0, print = 0, st = 0, kind = 0, integer = 0;
	int casing = 0, ref = 0;
	int local = !strcmp(argv[0], "local");
	const char *p;

	if (local && !func_depth) {
		sherr("local: can only be used in a function\n");
		return 1;
	}
	for (i = 1; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (p = argv[i] + 1; *p; p++) {
			switch (*p) {
			case 'x': export = argv[i][0] == '-' ? 1 : 2; break;
			case 'r': ro = 1; break;
			case 'g': global = 1; break;
			case 'f': funcs = funcs == 1 ? 1 : 2; break;
			case 'F': funcs = 1; break;
			case 'p': print = 1; break;
			case 'a': kind = 1; break;
			case 'A': kind = 2; break;
			case 'i': integer = argv[i][0] == '-' ? 1 : -1; break;
			case 'n': ref = argv[i][0] == '-' ? 1 : -1; break;
			case 'l':
			case 'u':
			case 'c': casing = argv[i][0] == '-' ? *p : -*p; break;
			case 't':
			case 'I':
				break;
			default:
				sherr("%s: -%c: invalid option\n", argv[0], *p);
				return 2;
			}
		}
	}
	if (funcs) {
		if (i == argc) {
			func_list(funcs == 2);
			return 0;
		}
		for (; i < argc; i++) {
			struct node *fn = func_get(argv[i]);
			char *t;
			if (!fn) {
				st = 1;
				continue;
			}
			if (export) {
				func_export(argv[i], export == 1);
				continue;
			}
			if (funcs == 1) {
				printf("%s\n", argv[i]);
				continue;
			}
			t = func_text(argv[i], fn);
			fputs(t, stdout);
			free(t);
		}
		return st;
	}
	if (i == argc && local && !print) {
		var_locals();
		return 0;
	}
	if (i == argc) {
		if (print && !export && !ro)
			var_list(3);
		else
			var_list(export == 1 ? 1 : ro ? 2 : print ? 3 : 0);
		return 0;
	}
	if (print) {
		for (; i < argc; i++) {
			if (!var_declared(argv[i])) {
				sherr("%s: %s: not found\n", argv[0], argv[i]);
				st = 1;
				continue;
			}
			var_print_decl(argv[i]);
		}
		return st;
	}
	if (!strcmp(argv[0], "declare") || !strcmp(argv[0], "typeset"))
		local = func_depth && !global;
	{
		struct attrs at = { export, ro, local, kind, integer, casing, ref };
		for (; i < argc; i++) {
			if (local && !strcmp(argv[i], "-")) {
				if (!local_opts)
					local_opts = opts_save();
				continue;
			}
			const char *arg = argv[i] + (argv[i][0] == '\001');
			char *name = global && func_depth ? xstrndup(arg, name_len(arg)) : NULL;
			if (name)
				var_swap_global(name);
			st |= declare_one(argv[0], argv[i], &at);
			if (name)
				var_swap_global(name);
			free(name);
		}
	}
	return st;
}

static int b_export(int argc, char **argv)
{
	int i = 1, un = 0, st = 0, funcs = 0;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "-n"))
			un = 1;
		else if (!strcmp(argv[i], "-f"))
			funcs = 1;
		else if (!strcmp(argv[i], "-fn") || !strcmp(argv[i], "-nf"))
			funcs = un = 1;
		else if (!strcmp(argv[i], "-fp") || !strcmp(argv[i], "-pf"))
			funcs = 1;
		else if (!strcmp(argv[i], "--")) {
			i++;
			break;
		} else if (strcmp(argv[i], "-p")) {
			sherr("export: %s: invalid option\n", argv[i]);
			return 2;
		}
	}
	if (i == argc) {
		if (funcs)
			func_list(2);
		else
			var_list(1);
		return 0;
	}
	for (; funcs && i < argc; i++)
		if (func_export(argv[i], !un) < 0) {
			sherr("export: %s: not a function\n", argv[i]);
			st = 1;
		}
	{
		struct attrs at = { un ? 2 : 1, 0, 0, 0, 0, 0, 0 };
		for (; i < argc; i++)
			st |= declare_one("export", argv[i], &at);
	}
	return st;
}

static int b_readonly(int argc, char **argv)
{
	int i = 1, st = 0;
	while (i < argc && argv[i][0] == '-' && argv[i][1])
		i++;
	if (i == argc) {
		var_list(2);
		return 0;
	}
	{
		struct attrs at = { 0, 1, 0, 0, 0, 0, 0 };
		for (; i < argc; i++)
			st |= declare_one("readonly", argv[i], &at);
	}
	return st;
}

struct reading {
	const char *prompt, *array;
	int raw, silent, exact, fd;
	char delim;
	long limit;
	double timeout;
};

static int read_options(int argc, char **argv, struct reading *o, int *first)
{
	int i, j;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (j = 1; argv[i][j]; j++) {
			char c = argv[i][j], *end;
			const char *val = NULL;
			if (strchr("pnNdutai", c)) {
				val = argv[i][j + 1] ? argv[i] + j + 1 : i + 1 < argc ? argv[++i] : NULL;
				if (!val)
					return usage("read", "option requires an argument");
			}
			switch (c) {
			case 'r': o->raw = 1; break;
			case 's': o->silent = 1; break;
			case 'p': o->prompt = val; break;
			case 'd': o->delim = *val; break;
			case 'u': o->fd = atoi(val); break;
			case 'a': o->array = val; break;
			case 'e':
			case 'E':
			case 'i': break;
			case 'N':
			case 'n':
				o->exact = c == 'N';
				if (parse_int(val, &o->limit) < 0 || o->limit < 0)
					return usage("read", "invalid number") - 1;
				break;
			case 't':
				o->timeout = strtod(val, &end);
				if (*end || end == val || o->timeout < 0) {
					sherr("read: %s: invalid timeout specification\n", val);
					return 1;
				}
				break;
			default:
				sherr("read: -%c: invalid option\n", c);
				return 2;
			}
			if (val)
				break;
		}
	}
	*first = i;
	return 0;
}

static int ms_left(double timeout, const struct timespec *start)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int)((timeout - (now.tv_sec - start->tv_sec)) * 1000 - (now.tv_nsec - start->tv_nsec) / 1000000 + 0.999);
}

static int read_text(const struct reading *o, struct sbuf *line, struct sbuf *escaped)
{
	struct pollfd pf = { o->fd, POLLIN, 0 };
	struct timespec start;
	long count = 0;
	ssize_t r;
	char c;
	int left, ready;
	clock_gettime(CLOCK_MONOTONIC, &start);
	while (o->limit < 0 || count < o->limit) {
		int quoted = 0;
		if (o->timeout > 0) {
			left = ms_left(o->timeout, &start);
			ready = left > 0 ? poll(&pf, 1, left) : 0;
			if (ready < 0 && errno == EINTR && !(sigint && interactive))
				continue;
			if (!ready)
				return 142;
		}
		r = read(o->fd, &c, 1);
		if (r < 0 && errno == EINTR) {
			if (sigint && interactive)
				return 130;
			continue;
		}
		if (r <= 0)
			return 1;
		if (c == o->delim && !o->exact)
			break;
		if (c == '\\' && !o->raw) {
			if (read(o->fd, &c, 1) <= 0)
				return 1;
			if (c == '\n')
				continue;
			quoted = 1;
		}
		sb_putc(line, c);
		sb_putc(escaped, quoted);
		count++;
	}
	return 0;
}

struct fields {
	const char *text, *escaped, *ifs;
	size_t pos, len;
};

static int is_sep(const struct fields *f, size_t at)
{
	return at < f->len && !f->escaped[at] && f->text[at] && strchr(f->ifs, f->text[at]);
}

static int is_blank(const struct fields *f, size_t at)
{
	return is_sep(f, at) && strchr(" \t\n", f->text[at]);
}

static void skip_blanks(struct fields *f)
{
	while (is_blank(f, f->pos))
		f->pos++;
}

static char *next_field(struct fields *f)
{
	size_t start = f->pos;
	char *word;
	while (f->pos < f->len && !is_sep(f, f->pos))
		f->pos++;
	word = xstrndup(f->text + start, f->pos - start);
	skip_blanks(f);
	if (is_sep(f, f->pos) && (f->pos == start + strlen(word) || is_blank(f, f->pos - 1))) {
		f->pos++;
		skip_blanks(f);
	}
	return word;
}

static char *last_field(struct fields *f)
{
	size_t start = f->pos, end = f->len;
	char *word = next_field(f);
	if (f->pos == f->len)
		return word;
	free(word);
	while (end > start && is_blank(f, end - 1))
		end--;
	return xstrndup(f->text + start, end - start);
}

static int fill_array(const char *name, struct fields *f)
{
	long i = 0;
	if (arr_kind(name) == 2) {
		sherr("read: %s: not an indexed array\n", name);
		return 1;
	}
	if (arr_clear(name, 1) < 0)
		return 1;
	skip_blanks(f);
	while (f->pos < f->len) {
		char *word = next_field(f);
		arr_set(name, i++, NULL, word, 0);
		free(word);
	}
	return 0;
}

static int fill_names(char **names, int n, struct fields *f)
{
	int i, st = 0;
	skip_blanks(f);
	for (i = 0; i < n; i++) {
		char *word = i + 1 < n ? next_field(f) : last_field(f);
		st |= ref_set(names[i], word, 0) < 0;
		free(word);
	}
	return st;
}

static int read_prepare(const struct reading *o, struct termios *saved)
{
	struct termios t;
	int by_char = o->limit >= 0 || o->delim != '\n';
	if ((!o->silent && !by_char) || tcgetattr(o->fd, saved) < 0)
		return 0;
	t = *saved;
	if (o->silent)
		t.c_lflag &= ~ECHO;
	if (by_char) {
		t.c_lflag &= ~ICANON;
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
	}
	tcsetattr(o->fd, TCSADRAIN, &t);
	return 1;
}

int b_read(int argc, char **argv)
{
	struct reading o = { .delim = '\n', .limit = -1, .timeout = -1 };
	struct sbuf line = { 0 }, escaped = { 0 };
	struct fields f = { .ifs = ifs() };
	struct termios saved;
	char **names, *reply[] = { "REPLY", NULL };
	int i, n, first, changed, ended, st;
	if ((st = read_options(argc, argv, &o, &first)))
		return st;
	names = first < argc ? argv + first : reply;
	if (o.array && !is_name(o.array))
		return bad_ident("read", o.array);
	for (n = 0; names[n]; n++) {
		char *base, *sub;
		if (ref_split(names[n], &base, &sub) < 0)
			return bad_ident("read", names[n]);
		free(base);
		free(sub);
	}
	if (o.timeout > 1e6)
		o.timeout = 1e6;
	if (o.timeout >= 0 && o.timeout < 1e-6)
		return poll(&(struct pollfd){ o.fd, POLLIN, 0 }, 1, 0) > 0 ? 0 : 1;
	if (o.prompt && isatty(o.fd))
		dprintf(2, "%s", o.prompt);
	changed = read_prepare(&o, &saved);
	ended = read_text(&o, &line, &escaped);
	if (changed)
		tcsetattr(o.fd, TCSADRAIN, &saved);
	f.text = line.s ? line.s : "";
	f.escaped = escaped.s;
	f.len = line.len;
	if (o.array) {
		st = fill_array(o.array, &f);
	} else if (names == reply || o.exact) {
		st = ref_set(names[0], f.text, 0) < 0;
		for (i = 1; i < n; i++)
			st |= ref_set(names[i], "", 0) < 0;
	} else {
		st = fill_names(names, n, &f);
	}
	free(line.s);
	free(escaped.s);
	return st ? st : ended;
}

static char *find_source(const char *name)
{
	const char *p, *end;
	struct sbuf b = { 0 };
	struct stat st;
	size_t len;

	if (strchr(name, '/') || !shopts[SO_SOURCEPATH])
		return xstrdup(name);
	p = var_get("PATH");
	while (p && *p) {
		end = strchr(p, ':');
		len = end ? (size_t)(end - p) : strlen(p);
		b.len = 0;
		sb_put(&b, len ? p : ".", len ? len : 1);
		sb_putc(&b, '/');
		sb_puts(&b, name);
		if (stat(b.s, &st) == 0 && S_ISREG(st.st_mode))
			return sb_take(&b);
		if (!end)
			break;
		p = end + 1;
	}
	free(b.s);
	return xstrdup(name);
}

static int b_source(int argc, char **argv)
{
	struct posave ps;
	char *path, *text;
	int st;

	if (argc < 2)
		return usage(argv[0], "filename argument required");
	path = find_source(argv[1]);
	if (read_file(path, &text) < 0) {
		sherr("%s: %s\n", argv[1], strerror(errno));
		free(path);
		return 1;
	}
	if (argc > 2) {
		pos_save(&ps);
		pos_set(argc - 2, argv + 2);
	}
	source_depth++;
	frame_push("source", path);
	trace_level++;
	st = run_source(text, path);
	trace_level--;
	returning = 0;
	trap_run(TRAP_RETURN);
	frame_pop();
	source_depth--;
	if (argc > 2)
		pos_restore(&ps);
	free(text);
	free(path);
	return st;
}

static int b_eval(int argc, char **argv)
{
	struct sbuf b = { 0 };
	char *s;
	int i, st;
	for (i = 1; i < argc; i++) {
		if (i > 1)
			sb_putc(&b, ' ');
		sb_puts(&b, argv[i]);
	}
	if (!b.s)
		return 0;
	s = sb_take(&b);
	trace_level++;
	st = run_source(s, NULL);
	trace_level--;
	free(s);
	return st;
}

static int b_test(int argc, char **argv)
{
	return test_eval(argc, argv);
}

static int b_wait(int argc, char **argv)
{
	return jobs_wait(argc, argv);
}

static int b_jobs(int argc, char **argv)
{
	return jobs_list(argc, argv);
}

static int b_fg(int argc, char **argv)
{
	return job_fg(argc, argv, 0);
}

static int b_bg(int argc, char **argv)
{
	return job_fg(argc, argv, 1);
}

static int b_kill(int argc, char **argv)
{
	int i = 1, sig = SIGTERM, st = 0, j;
	long pid;
	pid_t p;

	if (argc < 2) {
		dprintf(2, "kill: usage: kill [-s sigspec | -n signum | -sigspec] pid | jobspec ... or kill -l [sigspec]\n");
		return 2;
	}
	if (!strcmp(argv[1], "-l") || !strcmp(argv[1], "-L")) {
		for (i = 2; i < argc; i++) {
			j = signum(argv[i]);
			if (*argv[i] >= '0' && *argv[i] <= '9' && (j = atoi(argv[i])) > 128)
				j -= 128;
			if (j < 0 || j >= NSIG_MAX) {
				sherr("kill: %s: invalid signal specification\n", argv[i]);
				st = 1;
			} else if (*argv[i] >= '0' && *argv[i] <= '9') {
				printf("%s\n", signame(j));
			} else {
				printf("%d\n", j);
			}
		}
		if (argc > 2)
			return st;
		for (j = 1; j < (int)(sizeof signames / sizeof *signames); j++)
			printf("%2d) SIG%s%c", j, signames[j], j % 5 ? '\t' : '\n');
		printf("\n");
		return 0;
	}
	if (!strcmp(argv[1], "-s") || !strcmp(argv[1], "-n")) {
		if (argc < 3)
			return usage("kill", "option requires an argument");
		sig = signum(argv[2]);
		i = 3;
	} else if (argv[1][0] == '-' && argv[1][1] && strcmp(argv[1], "--")) {
		sig = signum(argv[1] + 1);
		i = 2;
	} else if (!strcmp(argv[1], "--")) {
		i = 2;
	}
	if (sig < 0) {
		sherr("kill: %s: invalid signal specification\n", argv[i - 1]);
		return 1;
	}
	for (; i < argc; i++) {
		if (argv[i][0] == '%') {
			p = job_pid(argv[i]);
			if (!p) {
				sherr("kill: %s: no such job\n", argv[i]);
				st = 1;
				continue;
			}
		} else if (parse_int(argv[i], &pid) < 0) {
			sherr("kill: %s: arguments must be process or job IDs\n", argv[i]);
			st = 1;
			continue;
		} else {
			p = pid;
		}
		if (kill(p, sig) < 0) {
			sherr("kill: (%d) - %s\n", (int)p, strerror(errno));
			st = 1;
		} else if (argv[i][0] == '%' && jc && sig && sig != SIGCONT && sig != SIGSTOP) {
			kill(p, SIGCONT);
		}
	}
	return st;
}

static int describe(const char *name, int mode, int all, int nofunc)
{
	struct strv paths = { 0 };
	const char *a = alias_get(name);
	int i, n = 0, force = mode == 'P';
	if (force)
		mode = 'p';
#define MORE (all || !n)
	if (a && !force && mode != 'p') {
		if (mode == 'v')
			printf("alias %s='%s'\n", name, a);
		else if (mode == 't')
			printf("alias\n");
		else
			printf("%s is aliased to `%s'\n", name, a);
		n++;
	}
	if (MORE && is_reserved(name) && !force) {
		if (mode != 'p')
			printf(mode == 't' ? "keyword\n" : mode == 'v' ? "%s\n" : "%s is a shell keyword\n", name);
		n++;
	}
	if (MORE && func_get(name) && !force && !nofunc) {
		if (mode != 'p')
			printf(mode == 't' ? "function\n" : mode == 'v' ? "%s\n" : "%s is a function\n", name);
		if (!mode) {
			char *t = func_text(name, func_get(name));
			fputs(t, stdout);
			free(t);
		}
		n++;
	}
	if (MORE && builtin_get(name) && !force) {
		if (mode != 'p')
			printf(mode == 't' ? "builtin\n" : mode == 'v' ? "%s\n" : "%s is a shell builtin\n", name);
		n++;
	}
	if (MORE && strchr(name, '/')) {
		char *path = find_in_path(name);
		if (path)
			strv_push(&paths, path);
	} else if (MORE) {
		paths_of(name, &paths);
	}
	for (i = 0; i < paths.n && MORE; i++) {
		if (mode == 't')
			printf("file\n");
		else if (mode == 'v' || mode == 'p')
			printf("%s\n", paths.v[i]);
		else
			printf("%s is %s\n", name, paths.v[i]);
		n++;
	}
#undef MORE
	strv_free(&paths);
	return !n;
}

static int b_type(int argc, char **argv)
{
	int i = 1, mode = 0, all = 0, nofunc = 0, st = 0;
	const char *c;
	for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 't' || *c == 'p' || *c == 'P') {
				mode = *c;
			} else if (*c == 'a') {
				all = 1;
			} else if (*c == 'f') {
				nofunc = 1;
			} else {
				sherr("type: -%c: invalid option\n", *c);
				return 2;
			}
		}
	for (; i < argc; i++)
		if (describe(argv[i], mode, all, nofunc)) {
			if (!mode)
				sherr("type: %s: not found\n", argv[i]);
			st = 1;
		}
	return st;
}

static int b_command(int argc, char **argv)
{
	builtin_fn b;
	int i = 1, mode = 0, st = 0;

	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-v"))
			mode = 'v';
		else if (!strcmp(argv[i], "-V"))
			mode = 'V';
		else if (strcmp(argv[i], "-p")) {
			if (!strcmp(argv[i], "--"))
				i++;
			break;
		}
	}
	if (i == argc)
		return 0;
	if (mode) {
		for (st = 1; i < argc; i++)
			if (!describe(argv[i], mode == 'v' ? 'v' : 0, 0, 0))
				st = 0;
			else if (mode == 'V')
				sherr("command: %s: not found\n", argv[i]);
		return st;
	}
	b = builtin_get(argv[i]);
	if (b)
		return b(argc - i, argv + i);
	return run_external(argv + i);
}

static int b_let(int argc, char **argv)
{
	long v = 0;
	int i;
	if (argc < 2)
		return usage("let", "expression expected") - 1;
	for (i = 1; i < argc; i++)
		if (arith_eval(argv[i], &v) < 0)
			return 1;
	return v ? 0 : 1;
}

static int b_getopts(int argc, char **argv)
{
	static int sub = 1, last = -1;
	const char *opts, *arg, *o, *ind_s;
	char **args, buf[3] = { 0 };
	int nargs, ind, silent, c, loud = !var_get("OPTERR") || strcmp(var_get("OPTERR"), "0");

	if (argc < 3)
		return usage("getopts", "usage: getopts optstring name [arg ...]");
	opts = argv[1];
	silent = *opts == ':';
	args = argc > 3 ? argv + 3 : pos_v;
	nargs = argc > 3 ? argc - 3 : pos_n;
	ind_s = var_get("OPTIND");
	ind = ind_s ? atoi(ind_s) : 1;
	if (ind < 1)
		ind = 1;
	if (ind != last)
		sub = 1;
	if (ind > nargs || args[ind - 1][0] != '-' || !args[ind - 1][1]) {
		var_set(argv[2], "?", 0);
		goto end;
	}
	arg = args[ind - 1];
	if (sub == 1 && !strcmp(arg, "--")) {
		ind++;
		var_set(argv[2], "?", 0);
		goto end;
	}
	c = arg[sub];
	o = c == ':' ? NULL : strchr(opts, c);
	buf[0] = c;
	if (!o) {
		var_set(argv[2], "?", 0);
		if (silent) {
			var_set("OPTARG", buf, 0);
		} else {
			if (loud)
				dprintf(2, "%s: illegal option -- %c\n", arg0, c);
			var_unset("OPTARG");
		}
		if (!arg[++sub]) {
			ind++;
			sub = 1;
		}
		goto ok;
	}
	if (o[1] == ':') {
		if (arg[sub + 1]) {
			var_set("OPTARG", arg + sub + 1, 0);
			ind++;
		} else if (ind < nargs) {
			var_set("OPTARG", args[ind], 0);
			ind += 2;
		} else {
			ind++;
			if (silent) {
				var_set(argv[2], ":", 0);
				var_set("OPTARG", buf, 0);
			} else {
				var_set(argv[2], "?", 0);
				var_unset("OPTARG");
				if (loud)
					dprintf(2, "%s: option requires an argument -- %c\n", arg0, c);
			}
			sub = 1;
			goto ok;
		}
		sub = 1;
	} else {
		var_unset("OPTARG");
		if (!arg[++sub]) {
			ind++;
			sub = 1;
		}
	}
	var_set(argv[2], buf, 0);
ok:
	snprintf(buf, sizeof buf, "%d", ind);
	{
		char num[16];
		snprintf(num, sizeof num, "%d", ind);
		var_set("OPTIND", num, 0);
	}
	last = ind;
	return 0;
end:
	{
		char num[16];
		snprintf(num, sizeof num, "%d", ind);
		var_set("OPTIND", num, 0);
	}
	last = ind;
	sub = 1;
	return 1;
}

static int b_exec_stub(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return 0;
}

static int b_help(int argc, char **argv);
static int b_builtin(int argc, char **argv);
static int b_enable(int argc, char **argv);

static int b_suspend(int argc, char **argv)
{
	int force = argc > 1 && !strcmp(argv[1], "-f");
	if (!force && (!jc || login_shell)) {
		sherr("suspend: cannot suspend: %s\n", jc ? "a login shell" : "no job control");
		return 1;
	}
	kill(getpid(), SIGSTOP);
	return 0;
}

static int b_logout(int argc, char **argv)
{
	if (!login_shell) {
		sherr("logout: not login shell: use `exit'\n");
		return 1;
	}
	return b_exit(argc, argv);
}

static const struct {
	const char *name;
	builtin_fn fn;
} table[] = {
	{ ":", b_colon }, { ".", b_source }, { "[", b_test }, { "alias", b_alias },
	{ "bind", b_bind }, { "break", b_break }, { "builtin", b_builtin }, { "caller", b_caller }, { "cd", b_cd }, { "command", b_command }, { "compgen", b_compgen }, { "complete", b_complete }, { "compopt", b_compopt },
	{ "continue", b_continue },
	{ "declare", b_declare }, { "dirs", b_dirs }, { "disown", b_disown }, { "echo", b_echo }, { "enable", b_enable }, { "eval", b_eval }, { "exec", b_exec_stub },
	{ "exit", b_exit }, { "export", b_export }, { "fc", b_fc }, { "false", b_false }, { "getopts", b_getopts },
	{ "hash", b_hash }, { "help", b_help }, { "history", b_history }, { "jobs", b_jobs }, { "fg", b_fg }, { "bg", b_bg }, { "kill", b_kill },
	{ "let", b_let }, { "local", b_declare }, { "logout", b_logout }, { "mapfile", b_mapfile },
	{ "popd", b_popd }, { "printf", b_printf }, { "pushd", b_pushd }, { "pwd", b_pwd },
	{ "read", b_read }, { "readarray", b_mapfile }, { "readonly", b_readonly }, { "return", b_return }, { "set", b_set },
	{ "shift", b_shift }, { "shopt", b_shopt }, { "source", b_source }, { "suspend", b_suspend }, { "test", b_test }, { "times", b_times }, { "trap", b_trap },
	{ "true", b_colon }, { "type", b_type }, { "typeset", b_declare }, { "ulimit", b_ulimit }, { "umask", b_umask },
	{ "unalias", b_unalias }, { "unset", b_unset }, { "wait", b_wait },
};

static int b_help(int argc, char **argv)
{
	size_t i;
	(void)argc;
	(void)argv;
	printf("bsh, the Bishop shell. Builtin commands:\n");
	for (i = 0; i < sizeof table / sizeof *table; i++)
		printf("%-10s%s", table[i].name, (i + 1) % 6 ? "" : "\n");
	printf("\n");
	return 0;
}

static char disabled[sizeof table / sizeof *table];

static int builtin_index(const char *name)
{
	size_t i;
	for (i = 0; i < sizeof table / sizeof *table; i++)
		if (*table[i].name == *name && !strcmp(table[i].name, name))
			return i;
	return -1;
}

builtin_fn builtin_get(const char *name)
{
	int i = builtin_index(name);
	return i < 0 || disabled[i] ? NULL : table[i].fn;
}

static int b_builtin(int argc, char **argv)
{
	builtin_fn fn;
	if (argc > 1 && !strcmp(argv[1], "--")) {
		argc--;
		argv++;
	}
	if (argc < 2)
		return 0;
	fn = builtin_get(argv[1]);
	if (!fn) {
		sherr("builtin: %s: not a shell builtin\n", argv[1]);
		return 1;
	}
	return fn(argc - 1, argv + 1);
}

static int b_enable(int argc, char **argv)
{
	int count = sizeof table / sizeof *table, order[sizeof table / sizeof *table], i, j, k, off = 0, all = 0, st = 0;
	const char *c;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
		for (c = argv[i] + 1; *c; c++) {
			if (*c == 'n') {
				off = 1;
			} else if (*c == 'a') {
				all = 1;
			} else if (*c != 'p') {
				sherr("enable: -%c: invalid option\n", *c);
				return 2;
			}
		}
	if (i == argc) {
		for (k = 0; k < count; k++) {
			for (j = k; j > 0 && strcmp(table[order[j - 1]].name, table[k].name) > 0; j--)
				order[j] = order[j - 1];
			order[j] = k;
		}
		for (k = 0; k < count; k++)
			if (all || disabled[order[k]] == off)
				printf("enable %s%s\n", disabled[order[k]] ? "-n " : "", table[order[k]].name);
		return 0;
	}
	for (; i < argc; i++) {
		k = builtin_index(argv[i]);
		if (k < 0) {
			sherr("enable: %s: not a shell builtin\n", argv[i]);
			st = 1;
		} else {
			disabled[k] = off;
		}
	}
	return st;
}

const char *builtin_name(int i)
{
	return i >= 0 && (size_t)i < sizeof table / sizeof *table ? table[i].name : NULL;
}
