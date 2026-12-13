#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static int revert(FILE *in, FILE *out, int plain)
{
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, in) > 0) {
		char *p = line;
		int hi = -1, spaces = 0;
		if (!plain) {
			char *colon = strchr(line, ':');
			if (!colon)
				continue;
			fseek(out, strtol(line, NULL, 16), SEEK_SET);
			p = colon + 1;
		}
		for (; *p && *p != '\n'; p++) {
			int v = hexval((unsigned char)*p);
			if (v < 0) {
				if (!plain && *p == ' ' && ++spaces >= 2 && hi < 0)
					break;
				continue;
			}
			spaces = 0;
			if (hi < 0)
				hi = v;
			else {
				fputc(hi << 4 | v, out);
				hi = -1;
			}
		}
	}
	free(line);
	return 0;
}

int main(int argc, char **argv)
{
	unsigned char buf[256];
	int c, cols = 16, group = 2, plain = 0, rev = 0, upper = 0, include = 0;
	long long skip = 0, len = -1, off = 0;
	FILE *in = stdin, *out = stdout;
	size_t n, i;
	const char *name = "stdin";
	while ((c = getopt(argc, argv, "c:g:s:l:prui")) != -1)
		switch (c) {
		case 'c': cols = atoi(optarg); break;
		case 'g': group = atoi(optarg); break;
		case 's': skip = strtoll(optarg, NULL, 0); break;
		case 'l': len = strtoll(optarg, NULL, 0); break;
		case 'p': plain = 1; break;
		case 'r': rev = 1; break;
		case 'u': upper = 1; break;
		case 'i': include = 1; break;
		default:
			fprintf(stderr, "usage: xxd [-c COLS] [-g BYTES] [-s SKIP] [-l LEN] [-p] [-r] [-u] [-i] [IN [OUT]]\n");
			return 1;
		}
	if (cols < 1 || cols > 256)
		cols = 16;
	if (plain && cols == 16)
		cols = 30;
	if (optind < argc && strcmp(argv[optind], "-") && !(in = fopen(name = argv[optind], "rb"))) {
		perror(argv[optind]);
		return 2;
	}
	if (optind + 1 < argc && !(out = fopen(argv[optind + 1], rev ? "wb" : "w"))) {
		perror(argv[optind + 1]);
		return 3;
	}
	if (rev)
		return revert(in, out, plain);
	if (skip > 0 && fseek(in, skip, SEEK_SET) < 0)
		for (long long k = 0; k < skip && fgetc(in) != EOF; k++)
			;
	off = skip > 0 ? skip : 0;
	if (include) {
		char id[256];
		size_t k;
		for (k = 0; name[k] && k + 1 < sizeof id; k++)
			id[k] = isalnum((unsigned char)name[k]) ? name[k] : '_';
		id[k] = 0;
		if (in != stdin)
			fprintf(out, "unsigned char %s[] = {\n", id);
		long long total = 0;
		while ((len < 0 || total < len) && (n = fread(buf, 1, len >= 0 && len - total < 12 ? (size_t)(len - total) : 12, in)) > 0) {
			fputs("  ", out);
			for (i = 0; i < n; i++)
				fprintf(out, upper ? "0X%02X" : "0x%02x", buf[i]), fputs(i + 1 < n ? ", " : "", out);
			total += n;
			c = fgetc(in);
			if (c != EOF && (len < 0 || total < len)) {
				ungetc(c, in);
				fputs(",\n", out);
			} else
				fputc('\n', out);
		}
		if (in != stdin)
			fprintf(out, "};\nunsigned int %s_len = %lld;\n", id, total);
		return 0;
	}
	while (len != 0 && (n = fread(buf, 1, len >= 0 && len < cols ? (size_t)len : (size_t)cols, in)) > 0) {
		if (len > 0)
			len -= n;
		if (plain) {
			for (i = 0; i < n; i++)
				fprintf(out, upper ? "%02X" : "%02x", buf[i]);
			fputc('\n', out);
			continue;
		}
		fprintf(out, "%08llx:", off);
		for (i = 0; i < (size_t)cols; i++) {
			if (group && i % group == 0)
				fputc(' ', out);
			if (i < n)
				fprintf(out, upper ? "%02X" : "%02x", buf[i]);
			else
				fputs("  ", out);
		}
		fputs("  ", out);
		for (i = 0; i < n; i++)
			fputc(buf[i] >= 32 && buf[i] < 127 ? buf[i] : '.', out);
		fputc('\n', out);
		off += n;
	}
	return 0;
}
