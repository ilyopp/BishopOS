#include <stdio.h>
#include <termios.h>
#include <unistd.h>

int main(void)
{
	struct termios t;
	if (tcgetattr(2, &t) == 0) {
		t.c_cflag |= CREAD;
		t.c_iflag &= ~(IGNBRK | INLCR | IGNCR | IXOFF | IUCLC | IXANY);
		t.c_iflag |= BRKINT | ICRNL | IMAXBEL;
		t.c_oflag &= ~(OLCUC | OCRNL | ONOCR | ONLRET | TABDLY);
		t.c_oflag |= OPOST | ONLCR;
		t.c_lflag &= ~(ECHONL | NOFLSH | TOSTOP | ECHOPRT);
		t.c_lflag |= ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE;
		t.c_cc[VINTR] = 3;
		t.c_cc[VQUIT] = 28;
		t.c_cc[VERASE] = 127;
		t.c_cc[VKILL] = 21;
		t.c_cc[VEOF] = 4;
		t.c_cc[VSTART] = 17;
		t.c_cc[VSTOP] = 19;
		t.c_cc[VSUSP] = 26;
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		tcsetattr(2, TCSADRAIN, &t);
	}
	if (isatty(1))
		fputs("\033c\033[!p\033[?25h\033[0m", stdout);
	return 0;
}
