#include <unistd.h>

int main(void)
{
	return write(1, "\033[H\033[2J\033[3J", 11) == 11 ? 0 : 1;
}
