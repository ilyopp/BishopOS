#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <termios.h>
#include "bsh.h"

int interactive;
int dash_c;
int script_file;
int login_shell;
volatile int sigint;
long history_typed;

static int read_line(int fd, struct sbuf *b)
{
	char c;
	ssize_t r;
	int got = 0;
	for (;;) {
		r = read(fd, &c, 1);
		if (r < 0 && errno == EINTR) {
			if (interactive && sigint)
				return -1;
			continue;
		}
		if (r <= 0)
			return got;
		got = 1;
		sb_putc(b, c);
		if (c == '\n')
			return 1;
	}
}

static void prompt_hooks(void)
{
	struct winsize ws;
	char num[16], **cmds, **keys;
	int i, n, st = status;
	if (option_shopt("checkwinsize") && ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_col) {
		snprintf(num, sizeof num, "%d", ws.ws_col);
		var_set("COLUMNS", num, 0);
		snprintf(num, sizeof num, "%d", ws.ws_row);
		var_set("LINES", num, 0);
	}
	n = arr_list("PROMPT_COMMAND", &cmds, &keys);
	for (i = 0; i < n; i++) {
		status = st;
		run_source(cmds[i], NULL);
		free(cmds[i]);
		free(keys[i]);
	}
	free(cmds);
	free(keys);
	status = st;
}

static void source_if(const char *dir, const char *name)
{
	struct sbuf b = { 0 };
	struct stat st;
	char *text;
	if (!dir)
		return;
	sb_puts(&b, dir);
	sb_puts(&b, name);
	if (stat(b.s, &st) == 0 && S_ISREG(st.st_mode) && read_file(b.s, &text) == 0) {
		run_source(text, b.s);
		free(text);
	}
	free(b.s);
}

static void interactive_loop(void)
{
	struct sbuf line = { 0 };
	size_t used;
	struct sbuf buf = { 0 }, ps = { 0 };
	const char *p1;
	char *text;
	int r;

	for (;;) {
		job_reap();
		ps.len = 0;
		if (buf.len) {
			p1 = var_get("PS2");
			prompt_text(p1 ? p1 : "> ", &ps);
		} else {
			prompt_hooks();
			p1 = var_get("PS1");
			prompt_text(p1 ? p1 : "\\u@\\h:\\w\\$ ", &ps);
		}
		sigint = 0;
		cmd_seq++;
		line.len = 0;
		r = edit_line(ps.s ? ps.s : "", &line);
		if (r == -3) {
			write_all(2, ps.s, ps.len);
			used = buf.len;
			r = read_line(0, &buf);
			if (r <= 0 && !buf.len)
				break;
		} else if (r == 0) {
			if (!buf.len) {
				if (exit_blocked())
					continue;
				break;
			}
			buf.len = 0;
			continue;
		} else if (r < 0) {
			buf.len = 0;
			continue;
		} else {
			used = buf.len;
			sb_puts(&buf, line.s ? line.s : "");
			sb_putc(&buf, '\n');
		}
		if (option_get("histexpand") && buf.len > used) {
			r = history_expand(buf.s + used, &text);
			if (r < 0) {
				buf.len = 0;
				status = 1;
				continue;
			}
			if (r)
				write_all(2, text, strlen(text));
			if (r == 2) {
				history_add(text);
				free(text);
				buf.len = 0;
				continue;
			}
			buf.len = used;
			sb_puts(&buf, text);
			free(text);
		}
		if (check_source(buf.s, NULL) == P_INCOMPLETE)
			continue;
		if (option_get("history")) {
			r = history_count() + history_base();
			history_add(buf.s);
			history_typed = r != history_count() + history_base() ? cmd_seq : 0;
		}
		sigint = 0;
		if ((p1 = var_get("PS0"))) {
			ps.len = 0;
			prompt_text(p1, &ps);
			write_all(2, ps.s ? ps.s : "", ps.len);
		}
		run_source(buf.s, NULL);
		buf.len = 0;
		buf.s[0] = 0;
	}
	dprintf(2, "exit\n");
	free(buf.s);
	free(ps.s);
	free(line.s);
}

static void stream_loop(int fd, const char *name)
{
	struct sbuf buf = { 0 };
	int r;
	for (;;) {
		r = read_line(fd, &buf);
		if (r <= 0 && !buf.len)
			break;
		if (r > 0 && check_source(buf.s, name) == P_INCOMPLETE)
			continue;
		if (syntax_only)
			status = check_syntax(buf.s, name) ? 2 : status;
		else
			run_source(buf.s, name);
		buf.len = 0;
		buf.s[0] = 0;
		if (r <= 0)
			break;
	}
	free(buf.s);
}

static int set_flags(const char *s)
{
	int on = *s == '-';
	for (s++; *s; s++) {
		if (*s == 'i') {
			interactive = on;
		} else if (*s != 'l' && *s != 's' && option_letter(*s, on) < 0) {
			dprintf(2, "bsh: -%c: invalid option\n", *s);
			return -1;
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd = NULL, *file = NULL;
	char *text;
	int i = 1, login = argv[0][0] == '-', force_i = 0, read_stdin = 0, want_cmd = 0;
	setvbuf(stdout, NULL, _IONBF, 0);

	shell_pid = getpid();
	arg0 = shell_name = argv[0];
	opts_init();
	builtins_init();
	var_init(environ);
	{
		const char *base = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
		if (!strcmp(base, "test") || !strcmp(base, "[") || !strcmp(base, "printf") || !strcmp(base, "pwd"))
		{
			argv[0] = shell_name = (char *)base;
			return builtin_get(base)(argc, argv);
		}
	}
	for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "-o") || !strcmp(argv[i], "+o")) {
			if (++i >= argc) {
				option_list(argv[i - 1][0] == '+');
				return 0;
			}
			if (option_set("bsh", argv[i], argv[i - 1][0] == '-'))
				return 2;
			continue;
		}
		if (!strcmp(argv[i], "-O") || !strcmp(argv[i], "+O")) {
			char *v[] = { "shopt", argv[i][0] == '-' ? "-s" : "-u", i + 1 < argc ? argv[i + 1] : NULL, NULL };
			if (b_shopt(v[2] ? 3 : 2, v))
				return 2;
			if (++i >= argc)
				return 0;
			continue;
		}
		if (!strcmp(argv[i], "--login")) {
			login = 1;
			continue;
		}
		{
			char flags[64];
			const char *a = argv[i];
			size_t k, n = 0;
			int on = a[0] == '-', named = 0;
			if (strlen(a) >= sizeof flags || a[1] == '-') {
				dprintf(2, "bsh: %s: invalid option\n", a);
				return 2;
			}
			for (k = 0; a[k]; k++) {
				if (k && on && a[k] == 'c')
					want_cmd = 1;
				else if (k && on && a[k] == 'l')
					login = 1;
				else if (k && a[k] == 'o')
					named = 1;
				else
					flags[n++] = a[k];
			}
			flags[n] = 0;
			if (on && strchr(flags, 'i'))
				force_i = 1;
			if (on && strchr(flags, 's'))
				read_stdin = 1;
			if (n > 1 && set_flags(flags) < 0)
				return 2;
			if (named) {
				if (++i >= argc) {
					dprintf(2, "bsh: %s: option requires an argument\n", a);
					return 2;
				}
				if (option_set("bsh", argv[i], on))
					return 2;
			}
		}
	}
	if (want_cmd) {
		if (i >= argc) {
			dprintf(2, "bsh: -c: option requires an argument\n");
			return 2;
		}
		cmd = argv[i++];
		if (i < argc)
			arg0 = argv[i++];
		pos_set(argc - i, argv + i);
		dash_c = 1;
		if (syntax_only)
			return check_syntax(cmd, NULL);
		run_source(cmd, NULL);
		shell_exit(status);
	}
	if (i < argc && !read_stdin) {
		file = argv[i++];
		arg0 = (char *)file;
		pos_set(argc - i, argv + i);
		if (read_file(file, &text) < 0) {
			dprintf(2, "bsh: %s: %s\n", file, strerror(errno));
			return errno == ENOENT ? 127 : 126;
		}
		if (syntax_only)
			return check_syntax(text, file);
		script_file = 1;
		run_source(text, file);
		free(text);
		shell_exit(status);
	}
	pos_set(argc - i, argv + i);
	interactive = force_i || (isatty(0) && isatty(2));
	login_shell = login;
	if (interactive) {
		shopts[SO_ALIASES] = 1;
		option_set("bsh", "history", 1);
		option_set("bsh", "histexpand", 1);
		signals_init();
		job_init();
		if (login) {
			source_if("", "/etc/profile");
			source_if(var_get("HOME"), "/.profile");
		}
		source_if("", "/etc/bshrc");
		source_if(var_get("HOME"), "/.bshrc");
		history_load();
		interactive_loop();
	} else {
		stream_loop(0, NULL);
	}
	shell_exit(status);
}
