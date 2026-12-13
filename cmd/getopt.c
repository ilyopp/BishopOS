#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *name = "getopt", *shorts = "", *longs = "";
static int quiet, errors, alternative, traditional;

static void quote(const char *s)
{
	putchar(' ');
	if (traditional) {
		fputs(s, stdout);
		return;
	}
	putchar('\'');
	for (; *s; s++)
		if (*s == '\'')
			fputs("'\\''", stdout);
		else
			putchar(*s);
	putchar('\'');
}

static int long_kind(const char *opt, size_t len, char *full, size_t n)
{
	const char *p = longs;
	int matches = 0, kind = -1;
	while (*p) {
		size_t l = strcspn(p, ",");
		size_t nl = l;
		int k = 0;
		while (nl && p[nl - 1] == ':') {
			nl--;
			k++;
		}
		if (nl >= len && !strncmp(p, opt, len)) {
			snprintf(full, n, "%.*s", (int)nl, p);
			if (nl == len)
				return k;
			matches++;
			kind = k;
		}
		p += l + (p[l] == ',');
	}
	return matches == 1 ? kind : matches ? -2 : -1;
}

static void err(const char *fmt, const char *a)
{
	if (!quiet) {
		fprintf(stderr, "%s: ", name);
		fprintf(stderr, fmt, a);
		fputc('\n', stderr);
	}
	errors = 1;
}

int main(int argc, char **argv)
{
	char **rest = NULL;
	int i = 1, nrest = 0, done = 0;
	if (argc > 1 && argv[1][0] != '-') {
		shorts = argv[1];
		i = 2;
		traditional = 1;
	} else {
		for (; i < argc; i++) {
			if (!strcmp(argv[i], "--")) {
				i++;
				break;
			}
			if ((!strcmp(argv[i], "-o") || !strcmp(argv[i], "--options")) && i + 1 < argc)
				shorts = argv[++i];
			else if ((!strcmp(argv[i], "-l") || !strcmp(argv[i], "--longoptions")) && i + 1 < argc)
				longs = argv[++i];
			else if ((!strcmp(argv[i], "-n") || !strcmp(argv[i], "--name")) && i + 1 < argc)
				name = argv[++i];
			else if (!strcmp(argv[i], "-q") || !strcmp(argv[i], "--quiet"))
				quiet = 1;
			else if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--alternative"))
				alternative = 1;
			else if (!strcmp(argv[i], "-T") || !strcmp(argv[i], "--test"))
				return 4;
			else {
				fprintf(stderr, "usage: getopt -o SHORTOPTS [-l LONGOPTS] [-n NAME] [-q] [-a] -- ARGS\n");
				return 2;
			}
		}
	}
	if (*shorts == '+' || *shorts == '-')
		shorts++;
	if (!(rest = calloc(argc + 1, sizeof *rest)))
		return 3;
	for (; i < argc; i++) {
		char *a = argv[i];
		if (done || a[0] != '-' || !a[1]) {
			rest[nrest++] = a;
			continue;
		}
		if (!strcmp(a, "--")) {
			done = 1;
			continue;
		}
		if (a[1] == '-' || (alternative && a[1] != '-')) {
			char full[256], *opt = a + (a[1] == '-' ? 2 : 1), *eq = strchr(opt, '=');
			size_t len = eq ? (size_t)(eq - opt) : strlen(opt);
			int k = long_kind(opt, len, full, sizeof full);
			if (k == -1 && alternative && a[1] != '-')
				goto shortopt;
			if (k < 0) {
				err(k == -2 ? "option '--%s' is ambiguous" : "unrecognized option '--%s'", opt);
				continue;
			}
			printf(" --%s", full);
			if (k == 1) {
				if (eq)
					quote(eq + 1);
				else if (i + 1 < argc)
					quote(argv[++i]);
				else
					err("option '--%s' requires an argument", full);
			} else if (k == 2)
				quote(eq ? eq + 1 : "");
			else if (eq)
				err("option '--%s' doesn't allow an argument", full);
			continue;
		}
shortopt:
		for (char *p = a + 1; *p; p++) {
			const char *s = *p != ':' ? strchr(shorts, *p) : NULL;
			char opt[2] = { *p, 0 };
			if (!s) {
				err("invalid option -- '%s'", opt);
				continue;
			}
			printf(" -%c", *p);
			if (s[1] == ':') {
				if (p[1]) {
					quote(p + 1);
				} else if (s[2] == ':')
					quote("");
				else if (i + 1 < argc)
					quote(argv[++i]);
				else
					err("option requires an argument -- '%s'", opt);
				break;
			}
		}
	}
	printf(" --");
	for (i = 0; i < nrest; i++)
		quote(rest[i]);
	putchar('\n');
	return errors;
}
