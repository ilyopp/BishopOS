#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	char buf[256] = "", *p, *end;
	FILE *f = fopen(argc > 1 && !strcmp(argv[1], "--all") ? "/sys/devices/system/cpu/present" : "/sys/devices/system/cpu/online", "r");
	long n = 0, a, b;
	if (f) {
		if (!fgets(buf, sizeof buf, f))
			buf[0] = 0;
		fclose(f);
	}
	for (p = buf; *p && *p != '\n'; p = *end ? end + 1 : end) {
		a = strtol(p, &end, 10);
		b = *end == '-' ? strtol(end + 1, &end, 10) : a;
		if (end == p)
			break;
		n += b - a + 1;
	}
	printf("%ld\n", n > 0 ? n : 1);
	return 0;
}
