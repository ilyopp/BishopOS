#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char *args[6] = { "host" };
	int n = 1, i = 1;
	if (i < argc && (!strncmp(argv[i], "-type=", 6) || !strncmp(argv[i], "-q=", 3))) {
		args[n++] = "-t";
		args[n++] = strchr(argv[i++], '=') + 1;
	}
	if (argc - i < 1 || argc - i > 2 || *argv[i] == '-') {
		fprintf(stderr, "usage: nslookup [-type=TYPE] NAME|ADDRESS [SERVER]\n");
		return 1;
	}
	while (i < argc)
		args[n++] = argv[i++];
	execvp("host", args);
	perror("nslookup: host");
	return 1;
}
