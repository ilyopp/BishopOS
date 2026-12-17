#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/utsname.h>
#include "bsh.h"

static void value(struct sbuf *o, const char *s, int expand)
{
	for (; *s; s++) {
		if (expand && strchr("\\$`", *s))
			sb_putc(o, '\\');
		sb_putc(o, *s);
	}
}

static void clock_part(struct sbuf *o, const char *fmt, int expand)
{
	char buf[256];
	time_t now = time(NULL);
	struct tm *tm = localtime(&now);
	if (tm && strftime(buf, sizeof buf, fmt, tm))
		value(o, buf, expand);
}

static void place(struct sbuf *o, int tail, int expand)
{
	const char *home = var_get("HOME"), *cwd = *cwd_get() ? cwd_get() : "?", *v = strrchr(cwd, '/');
	size_t n = home ? strlen(home) : 0;
	int inside = n > 1 && !strncmp(cwd, home, n) && (!cwd[n] || cwd[n] == '/');
	if (tail) {
		value(o, inside && !cwd[n] ? "~" : v && v[1] ? v + 1 : cwd, expand);
		return;
	}
	if (inside)
		sb_putc(o, '~');
	value(o, inside ? cwd + n : cwd, expand);
}

void prompt_text(const char *ps, struct sbuf *out)
{
	struct sbuf b = { 0 };
	struct utsname u;
	const char *p, *v, *e;
	char num[256], *text;
	int expand = option_shopt("promptvars"), c, n, st = status, sub = cmdsub_status, failed = exp_failed;

	for (p = ps; *p; p++) {
		if (*p != '\\' || !p[1]) {
			sb_putc(&b, *p);
			continue;
		}
		switch (*++p) {
		case 'u':
			if (!(v = var_get("USER"))) {
				struct passwd *pw = getpwuid(geteuid());
				v = pw ? pw->pw_name : geteuid() ? "user" : "root";
			}
			value(&b, v, expand);
			break;
		case 'h':
		case 'H':
			if (uname(&u) < 0)
				strcpy(u.nodename, "bishop");
			if (*p == 'h' && strchr(u.nodename, '.'))
				*strchr(u.nodename, '.') = 0;
			value(&b, u.nodename, expand);
			break;
		case 'w':
		case 'W': place(&b, *p == 'W', expand); break;
		case '$': value(&b, getuid() ? "$" : "#", expand); break;
		case 's': sb_puts(&b, "bsh"); break;
		case 'v':
		case 'V': sb_puts(&b, "1.0"); break;
		case 't': clock_part(&b, "%H:%M:%S", expand); break;
		case 'T': clock_part(&b, "%I:%M:%S", expand); break;
		case 'A': clock_part(&b, "%H:%M", expand); break;
		case '@': clock_part(&b, "%I:%M %p", expand); break;
		case 'd': clock_part(&b, "%a %b %d", expand); break;
		case 'D':
			e = p[1] == '{' ? strchr(p, '}') : NULL;
			if (!e)
				break;
			snprintf(num, sizeof num, "%.*s", (int)(e - p - 2), p + 2);
			clock_part(&b, *num ? num : "%X", expand);
			p = e;
			break;
		case 'j':
		case '!':
		case '#':
			n = *p == 'j' ? jobs_count() : *p == '#' ? (int)cmd_seq : history_base() + history_count();
			snprintf(num, sizeof num, "%d", n);
			sb_puts(&b, num);
			break;
		case 'l':
			n = readlink("/proc/self/fd/0", num, sizeof num - 1);
			num[n > 0 ? n : 0] = 0;
			v = strrchr(num, '/');
			value(&b, v && isatty(0) ? v + 1 : "tty", expand);
			break;
		case 'n': sb_putc(&b, '\n'); break;
		case 'r': sb_putc(&b, '\r'); break;
		case 'a': sb_putc(&b, 7); break;
		case 'e': sb_putc(&b, 27); break;
		case '[':
		case ']': break;
		case '\\': value(&b, "\\", expand); break;
		default:
			if (*p >= '0' && *p <= '7') {
				for (c = n = 0; n < 3 && *p >= '0' && *p <= '7'; n++)
					c = c * 8 + *p++ - '0';
				p--;
				if (c)
					sb_putc(&b, c);
				break;
			}
			value(&b, "\\", expand);
			sb_putc(&b, *p);
		}
	}
	if (b.len && expand && strpbrk(b.s, "$`\\")) {
		text = expand_heredoc(b.s);
		sb_puts(out, text);
		free(text);
		status = st;
		cmdsub_status = sub;
		exp_failed = failed;
	} else if (b.len) {
		sb_puts(out, b.s);
	}
	free(b.s);
}
