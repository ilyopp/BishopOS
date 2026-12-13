#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *colors[] = { "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white", NULL, "default" };

static int color(const char *s)
{
	int i;
	for (i = 0; i < 10; i++)
		if (colors[i] && !strcmp(s, colors[i]))
			return i;
	return -1;
}

static int onoff(const char *s)
{
	return !strcmp(s, "on") ? 1 : !strcmp(s, "off") ? 0 : -1;
}

int main(int argc, char **argv)
{
	int i, v;
	for (i = 1; i < argc; i++) {
		const char *a = argv[i] + (argv[i][0] == '-' && argv[i][1] == '-' ? 2 : argv[i][0] == '-' ? 1 : 0);
		const char *arg = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "reset"))
			fputs("\033c", stdout);
		else if (!strcmp(a, "initialize") || !strcmp(a, "init"))
			fputs("\033[0m\033[?25h\033[?7h", stdout);
		else if (!strcmp(a, "clear")) {
			if (arg && !strcmp(arg, "rest")) {
				fputs("\033[J", stdout);
				i++;
			} else {
				if (arg && !strcmp(arg, "all"))
					i++;
				fputs("\033[H\033[2J", stdout);
			}
		} else if (!strcmp(a, "default"))
			fputs("\033[0m", stdout);
		else if (arg && (!strcmp(a, "cursor") || !strcmp(a, "linewrap") || !strcmp(a, "bold") || !strcmp(a, "half-bright") ||
				 !strcmp(a, "reverse") || !strcmp(a, "underline") || !strcmp(a, "blink"))) {
			if ((v = onoff(arg)) < 0)
				goto usage;
			i++;
			if (!strcmp(a, "cursor"))
				fputs(v ? "\033[?25h" : "\033[?25l", stdout);
			else if (!strcmp(a, "linewrap"))
				fputs(v ? "\033[?7h" : "\033[?7l", stdout);
			else if (!strcmp(a, "bold"))
				fputs(v ? "\033[1m" : "\033[22m", stdout);
			else if (!strcmp(a, "half-bright"))
				fputs(v ? "\033[2m" : "\033[22m", stdout);
			else if (!strcmp(a, "reverse"))
				fputs(v ? "\033[7m" : "\033[27m", stdout);
			else if (!strcmp(a, "underline"))
				fputs(v ? "\033[4m" : "\033[24m", stdout);
			else
				fputs(v ? "\033[5m" : "\033[25m", stdout);
		} else if (arg && (!strcmp(a, "foreground") || !strcmp(a, "background"))) {
			if ((v = color(arg)) < 0)
				goto usage;
			i++;
			printf("\033[%dm", (a[0] == 'f' ? 30 : 40) + v);
		} else if (arg && !strcmp(a, "blank")) {
			i++;
			if (!strcmp(arg, "force"))
				fputs("\033[9;0]\033[14;0]", stdout);
			else if (!strcmp(arg, "poke"))
				fputs("\033[13]", stdout);
			else
				printf("\033[9;%d]", atoi(arg));
		} else
			goto usage;
	}
	if (argc == 1)
		goto usage;
	return 0;
usage:
	fprintf(stderr, "usage: setterm [--reset] [--initialize] [--clear [all|rest]] [--default] [--cursor on|off]\n"
			"               [--linewrap on|off] [--bold on|off] [--reverse on|off] [--underline on|off]\n"
			"               [--blink on|off] [--foreground COLOR] [--background COLOR] [--blank MIN|force|poke]\n");
	return 1;
}
