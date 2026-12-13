#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SYS_swapon 167
#define SYS_swapoff 168

static int show(void)
{
	FILE *f = fopen("/proc/swaps", "r");
	char line[512];
	if (!f) {
		dprintf(2, "swapon: /proc/swaps: %s\n", strerror(errno));
		return 1;
	}
	while (fgets(line, sizeof line, f))
		fputs(line, stdout);
	fclose(f);
	return 0;
}

int main(int argc, char **argv)
{
	const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	int off = !strcmp(name, "swapoff"), bad = 0, i;
	if (argc == 1)
		return off ? (dprintf(2, "usage: swapoff DEVICE|FILE...\n"), 2) : show();
	for (i = 1; i < argc; i++)
		if ((off ? syscall(SYS_swapoff, argv[i]) : syscall(SYS_swapon, argv[i], 0)) < 0) {
			dprintf(2, "%s: %s: %s\n", name, argv[i], errno == EINVAL ? "not a swap area (see mkswap)" : strerror(errno));
			bad = 1;
		}
	return bad;
}
