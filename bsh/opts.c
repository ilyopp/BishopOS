#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "bsh.h"

int opt_allexport, opt_brace = 1, opt_errtrace, opt_functrace, opt_noclobber, opt_posix, opt_verbose;
int shopts[SO_COUNT];

static int emacs_mode, hashall = 1, histexpand, history_on, ignoreeof, comments = 1, keyword, nolog, notify,
	onecmd, physical, privileged, vi_mode;

static const struct {
	const char *name;
	char letter;
	int *val;
} options[] = {
	{ "allexport", 'a', &opt_allexport },
	{ "braceexpand", 'B', &opt_brace },
	{ "emacs", 0, &emacs_mode },
	{ "errexit", 'e', &opt_errexit },
	{ "errtrace", 'E', &opt_errtrace },
	{ "functrace", 'T', &opt_functrace },
	{ "hashall", 'h', &hashall },
	{ "histexpand", 'H', &histexpand },
	{ "history", 0, &history_on },
	{ "ignoreeof", 0, &ignoreeof },
	{ "interactive-comments", 0, &comments },
	{ "keyword", 'k', &keyword },
	{ "monitor", 'm', &jc },
	{ "noclobber", 'C', &opt_noclobber },
	{ "noexec", 'n', &syntax_only },
	{ "noglob", 'f', &opt_noglob },
	{ "nolog", 0, &nolog },
	{ "notify", 'b', &notify },
	{ "nounset", 'u', &opt_nounset },
	{ "onecmd", 't', &onecmd },
	{ "physical", 'P', &physical },
	{ "pipefail", 0, &opt_pipefail },
	{ "posix", 0, &opt_posix },
	{ "privileged", 'p', &privileged },
	{ "verbose", 'v', &opt_verbose },
	{ "vi", 0, &vi_mode },
	{ "xtrace", 'x', &opt_xtrace },
};

#define NOPTIONS ((int)(sizeof options / sizeof *options))

static const struct {
	const char *name;
	int id;
	int on;
} names[] = {
	{ "autocd", SO_AUTOCD, 0 },
	{ "cdspell", -1, 0 },
	{ "checkhash", -1, 0 },
	{ "checkjobs", -1, 0 },
	{ "checkwinsize", -1, 1 },
	{ "cmdhist", -1, 1 },
	{ "complete_fullquote", -1, 1 },
	{ "direxpand", -1, 0 },
	{ "dirspell", -1, 0 },
	{ "dotglob", SO_DOTGLOB, 0 },
	{ "execfail", SO_EXECFAIL, 0 },
	{ "expand_aliases", SO_ALIASES, 0 },
	{ "extglob", SO_EXTGLOB, 0 },
	{ "failglob", SO_FAILGLOB, 0 },
	{ "globasciiranges", -1, 1 },
	{ "globskipdots", -1, 1 },
	{ "globstar", SO_GLOBSTAR, 0 },
	{ "histappend", -1, 0 },
	{ "hostcomplete", -1, 1 },
	{ "huponexit", -1, 0 },
	{ "inherit_errexit", SO_INHERIT, 0 },
	{ "interactive_comments", -1, 1 },
	{ "lastpipe", SO_LASTPIPE, 0 },
	{ "lithist", -1, 0 },
	{ "no_empty_cmd_completion", -1, 0 },
	{ "nocaseglob", SO_NOCASEGLOB, 0 },
	{ "nocasematch", SO_NOCASEMATCH, 0 },
	{ "nullglob", SO_NULLGLOB, 0 },
	{ "patsub_replacement", SO_PATSUB, 1 },
	{ "progcomp", -1, 1 },
	{ "promptvars", -1, 1 },
	{ "shift_verbose", SO_SHIFT, 0 },
	{ "sourcepath", SO_SOURCEPATH, 1 },
	{ "xpg_echo", SO_XPGECHO, 0 },
};

#define NNAMES ((int)(sizeof names / sizeof *names))

static int stored[NNAMES];

static int *shopt_slot(int i)
{
	return names[i].id < 0 ? &stored[i] : &shopts[names[i].id];
}

void opts_init(void)
{
	int i;
	for (i = 0; i < NNAMES; i++)
		*shopt_slot(i) = names[i].on;
}

int option_get(const char *name)
{
	int i;
	for (i = 0; i < NOPTIONS; i++)
		if (!strcmp(options[i].name, name))
			return *options[i].val != 0;
	return -1;
}

static int change(int i, int on)
{
	if (options[i].val == &jc || (options[i].val == &syntax_only && interactive))
		return 0;
	*options[i].val = on;
	if (options[i].val == &vi_mode && on)
		emacs_mode = 0;
	if (options[i].val == &emacs_mode && on)
		vi_mode = 0;
	return 0;
}

const char *option_name(int i)
{
	return i < NOPTIONS ? options[i].name : NULL;
}

const char *shopt_name(int i)
{
	return i < NNAMES ? names[i].name : NULL;
}

int option_shopt(const char *name)
{
	int i;
	for (i = 0; i < NNAMES; i++)
		if (!strcmp(names[i].name, name))
			return *shopt_slot(i);
	return 0;
}

int option_set(const char *who, const char *name, int on)
{
	int i;
	for (i = 0; i < NOPTIONS; i++)
		if (!strcmp(options[i].name, name))
			return change(i, on);
	sherr("%s: %s: invalid option name\n", who, name);
	return 2;
}

int option_letter(char c, int on)
{
	int i;
	for (i = 0; i < NOPTIONS; i++)
		if (options[i].letter == c)
			return change(i, on);
	return -1;
}

void option_list(int reusable)
{
	int i;
	for (i = 0; i < NOPTIONS; i++)
		if (reusable)
			printf("set %co %s\n", *options[i].val ? '-' : '+', options[i].name);
		else
			printf("%-15s\t%s\n", options[i].name, *options[i].val ? "on" : "off");
}

char *option_flags(void)
{
	static const char order[] = "abefhikmnptuvxBCEHPT";
	struct sbuf b = { 0 };
	const char *c;
	int i;
	for (c = order; *c; c++) {
		if (*c == 'i' && interactive)
			sb_putc(&b, 'i');
		for (i = 0; i < NOPTIONS; i++)
			if (options[i].letter == *c && *options[i].val)
				sb_putc(&b, *c);
	}
	if (dash_c)
		sb_putc(&b, 'c');
	return sb_take(&b);
}

static void shopt_print(const char *name, int val, int reusable, int set)
{
	if (reusable)
		printf("%s %c%s %s\n", set ? "set" : "shopt", set ? (val ? '-' : '+') : '-', set ? "o" : val ? "s" : "u", name);
	else
		printf("%-20s\t%s\n", name, val ? "on" : "off");
}

int *local_opts;

int *opts_save(void)
{
	int i, *v = xmalloc(NOPTIONS * sizeof *v);
	for (i = 0; i < NOPTIONS; i++)
		v[i] = *options[i].val;
	return v;
}

void opts_restore(int *v)
{
	int i;
	for (i = 0; i < NOPTIONS; i++)
		change(i, v[i]);
	free(v);
}

int b_shopt(int argc, char **argv)
{
	int i, k, n, *slot, mode = -1, quiet = 0, print = 0, set = 0, st = 0;
	const char *p, *name;

	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		for (p = argv[i] + 1; *p; p++) {
			switch (*p) {
			case 's':
			case 'u':
				if (mode == (*p != 's')) {
					sherr("shopt: cannot set and unset shell options simultaneously\n");
					return 1;
				}
				mode = *p == 's';
				break;
			case 'q': quiet = 1; break;
			case 'p': print = 1; break;
			case 'o': set = 1; break;
			default:
				sherr("shopt: -%c: invalid option\n", *p);
				return 2;
			}
		}
	}
	n = set ? NOPTIONS : NNAMES;
	if (i == argc) {
		for (k = 0; k < n && !quiet; k++) {
			slot = set ? options[k].val : shopt_slot(k);
			if (mode < 0 || !!*slot == mode)
				shopt_print(set ? options[k].name : names[k].name, *slot, print, set);
		}
		return 0;
	}
	for (; i < argc; i++) {
		for (k = 0; k < n; k++) {
			name = set ? options[k].name : names[k].name;
			if (!strcmp(name, argv[i]))
				break;
		}
		if (k == n) {
			sherr("shopt: %s: invalid %s name\n", argv[i], set ? "option" : "shell option");
			st = 1;
			continue;
		}
		slot = set ? options[k].val : shopt_slot(k);
		if (mode >= 0) {
			if (set)
				change(k, mode);
			else
				*slot = mode;
			continue;
		}
		if (!*slot)
			st = 1;
		if (!quiet)
			shopt_print(name, *slot, print, set);
	}
	return st;
}
