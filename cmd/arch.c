#include <stdio.h>
#include <sys/utsname.h>

int main(void)
{
	struct utsname u;
	if (uname(&u) < 0) {
		perror("arch");
		return 1;
	}
	puts(u.machine);
	return 0;
}
