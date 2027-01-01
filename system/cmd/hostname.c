#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char name[65];
	if (argc == 1) {
		if (gethostname(name, sizeof name) < 0) {
			perror("hostname");
			return 1;
		}
		puts(name);
		return 0;
	}
	if (argc != 2 || !*argv[1] || strlen(argv[1]) > 64) {
		fprintf(stderr, "usage: hostname [name]\n");
		return 2;
	}
	if (sethostname(argv[1], strlen(argv[1])) < 0) {
		fprintf(stderr, "hostname: %s\n", strerror(errno));
		return 1;
	}
	return 0;
}
