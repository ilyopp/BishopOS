#ifndef _TERMIOS_H
#define _TERMIOS_H

#define NCCS 19

struct termios {
	unsigned int c_iflag;
	unsigned int c_oflag;
	unsigned int c_cflag;
	unsigned int c_lflag;
	unsigned char c_line;
	unsigned char c_cc[NCCS];
};

#define VTIME 5
#define VMIN  6

#define BRKINT 0000002
#define INPCK  0000020
#define ISTRIP 0000040
#define ICRNL  0000400
#define IXON   0002000

#define OPOST  0000001

#define CS8    0000060

#define ISIG   0000001
#define ICANON 0000002
#define ECHO   0000010
#define ECHONL 0000100
#define IEXTEN 0100000

#define TCSANOW   0
#define TCSADRAIN 1
#define TCSAFLUSH 2

int tcgetattr(int, struct termios *);
int tcsetattr(int, int, const struct termios *);

#endif
