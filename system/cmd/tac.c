#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tac(FILE *f)
{
	char *buf = NULL;
	size_t len = 0, cap = 0, n, start, end;
	for (;;) {
		if (len + 65536 > cap && !(buf = realloc(buf, cap = (cap + 65536) * 2))) {
			perror("tac");
			exit(1);
		}
		if (!(n = fread(buf + len, 1, 65536, f)))
			break;
		len += n;
	}
	if (ferror(f)) {
		free(buf);
		return 1;
	}
	for (end = len; end; end = start) {
		start = end;
		if (buf[start - 1] == '\n')
			start--;
		while (start && buf[start - 1] != '\n')
			start--;
		fwrite(buf + start, 1, end - start, stdout);
	}
	free(buf);
	return 0;
}

int main(int argc, char **argv)
{
	int i, status = 0;
	if (argc < 2)
		return tac(stdin);
	for (i = 1; i < argc; i++) {
		FILE *f = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
		if (!f) {
			perror(argv[i]);
			status = 1;
			continue;
		}
		status |= tac(f);
		if (f != stdin)
			fclose(f);
	}
	return status;
}
