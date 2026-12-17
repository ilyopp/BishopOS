#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char flags[16] = "-", *args[3] = { "ss", flags };
	int c, n = 1;
	while ((c = getopt(argc, argv, "46ailnprtuwx")) != -1) {
		if (c == 'r' || c == 'i')
			args[0] = c == 'r' ? "route" : "ifconfig";
		else if (c == '?' || c == 'w')
			goto usage;
		else if (!strchr(flags, c)) {
			flags[n++] = c;
			flags[n] = 0;
		}
	}
	if (optind < argc)
		goto usage;
	if (n == 1 || strcmp(args[0], "ss"))
		args[1] = NULL;
	execvp(args[0], args);
	perror("netstat");
	return 1;
usage:
	fprintf(stderr, "usage: netstat [-46alnptux] | -r | -i\n");
	return 1;
}
