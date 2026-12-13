#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>

static const struct flag {
	const char *name;
	int field;
	unsigned bit, mask;
} flags[] = {
	{ "parenb", 2, PARENB, 0 }, { "parodd", 2, PARODD, 0 }, { "cs5", 2, CS5, CSIZE }, { "cs6", 2, CS6, CSIZE },
	{ "cs7", 2, CS7, CSIZE }, { "cs8", 2, CS8, CSIZE }, { "hupcl", 2, HUPCL, 0 }, { "cstopb", 2, CSTOPB, 0 },
	{ "cread", 2, CREAD, 0 }, { "clocal", 2, CLOCAL, 0 }, { "crtscts", 2, CRTSCTS, 0 }, { "ignbrk", 0, IGNBRK, 0 },
	{ "brkint", 0, BRKINT, 0 }, { "ignpar", 0, IGNPAR, 0 }, { "parmrk", 0, PARMRK, 0 }, { "inpck", 0, INPCK, 0 },
	{ "istrip", 0, ISTRIP, 0 }, { "inlcr", 0, INLCR, 0 }, { "igncr", 0, IGNCR, 0 }, { "icrnl", 0, ICRNL, 0 },
	{ "ixon", 0, IXON, 0 }, { "ixoff", 0, IXOFF, 0 }, { "iuclc", 0, IUCLC, 0 }, { "ixany", 0, IXANY, 0 },
	{ "imaxbel", 0, IMAXBEL, 0 }, { "iutf8", 0, IUTF8, 0 }, { "opost", 1, OPOST, 0 }, { "olcuc", 1, OLCUC, 0 },
	{ "ocrnl", 1, OCRNL, 0 }, { "onlcr", 1, ONLCR, 0 }, { "onocr", 1, ONOCR, 0 }, { "onlret", 1, ONLRET, 0 },
	{ "isig", 3, ISIG, 0 }, { "icanon", 3, ICANON, 0 }, { "iexten", 3, IEXTEN, 0 }, { "echo", 3, ECHO, 0 },
	{ "echoe", 3, ECHOE, 0 }, { "echok", 3, ECHOK, 0 }, { "echonl", 3, ECHONL, 0 }, { "noflsh", 3, NOFLSH, 0 },
	{ "tostop", 3, TOSTOP, 0 }, { "echoprt", 3, ECHOPRT, 0 }, { "echoctl", 3, ECHOCTL, 0 }, { "echoke", 3, ECHOKE, 0 },
};

static const struct cc {
	const char *name;
	int index;
	unsigned char sane;
} ccs[] = { { "intr", VINTR, 3 },     { "quit", VQUIT, 28 },   { "erase", VERASE, 127 }, { "kill", VKILL, 21 },
	    { "eof", VEOF, 4 },	      { "eol", VEOL, 0 },      { "eol2", VEOL2, 0 },	 { "swtch", VSWTC, 0 },
	    { "start", VSTART, 17 },  { "stop", VSTOP, 19 },   { "susp", VSUSP, 26 },	 { "rprnt", VREPRINT, 18 },
	    { "werase", VWERASE, 23 }, { "lnext", VLNEXT, 22 }, { "discard", VDISCARD, 15 } };

static const unsigned speeds[][2] = { { 0, 0 },		  { 50, 1 },	       { 75, 2 },	    { 110, 3 },
				      { 134, 4 },	  { 150, 5 },	       { 200, 6 },	    { 300, 7 },
				      { 600, 010 },	  { 1200, 011 },       { 1800, 012 },	    { 2400, 013 },
				      { 4800, 014 },	  { 9600, 015 },       { 19200, 016 },	    { 38400, 017 },
				      { 57600, 010001 },  { 115200, 010002 },  { 230400, 010003 },  { 460800, 010004 },
				      { 500000, 010005 }, { 576000, 010006 },  { 921600, 010007 },  { 1000000, 010010 },
				      { 1152000, 010011 }, { 1500000, 010012 }, { 2000000, 010013 }, { 2500000, 010014 },
				      { 3000000, 010015 }, { 3500000, 010016 }, { 4000000, 010017 } };

static unsigned *field(struct termios *t, int f)
{
	return f == 0 ? &t->c_iflag : f == 1 ? &t->c_oflag : f == 2 ? &t->c_cflag : &t->c_lflag;
}

static unsigned speed_of(const struct termios *t)
{
	size_t i;
	for (i = 0; i < sizeof speeds / sizeof *speeds; i++)
		if (speeds[i][1] == (t->c_cflag & CBAUD))
			return speeds[i][0];
	return 0;
}

static const char *ccname(unsigned char c, char *buf)
{
	if (!c)
		return "<undef>";
	if (c == 127)
		return "^?";
	if (c < 32)
		snprintf(buf, 8, "^%c", c + 64);
	else
		snprintf(buf, 8, "%c", c);
	return buf;
}

static void show(int fd, const struct termios *t)
{
	struct winsize ws;
	char buf[8];
	size_t i;
	int f;
	printf("speed %u baud;", speed_of(t));
	if (ioctl(fd, TIOCGWINSZ, &ws) == 0)
		printf(" rows %d; columns %d;", ws.ws_row, ws.ws_col);
	printf(" line = %d;\n", t->c_line);
	for (i = 0; i < sizeof ccs / sizeof *ccs; i++)
		printf("%s = %s; ", ccs[i].name, ccname(t->c_cc[ccs[i].index], buf));
	printf("min = %d; time = %d;\n", t->c_cc[VMIN], t->c_cc[VTIME]);
	for (f = 2; f != 4; f = f == 2 ? 0 : f == 0 ? 1 : f == 1 ? 3 : 4) {
		const char *sep = "";
		for (i = 0; i < sizeof flags / sizeof *flags; i++) {
			unsigned v = *field((struct termios *)t, flags[i].field);
			if (flags[i].field != f)
				continue;
			if (flags[i].mask) {
				if ((v & flags[i].mask) == flags[i].bit) {
					printf("%s%s", sep, flags[i].name);
					sep = " ";
				}
				continue;
			}
			printf("%s%s%s", sep, v & flags[i].bit ? "" : "-", flags[i].name);
			sep = " ";
		}
		putchar('\n');
	}
}

static int parse_cc(const char *s, unsigned char *out)
{
	if (!strcmp(s, "undef") || !strcmp(s, "^-")) {
		*out = 0;
		return 0;
	}
	if (s[0] == '^' && s[1] && !s[2]) {
		*out = s[1] == '?' ? 127 : (unsigned char)(s[1] & 31);
		return 0;
	}
	if (s[0] && !s[1]) {
		*out = (unsigned char)s[0];
		return 0;
	}
	return -1;
}

static void sane(struct termios *t)
{
	size_t i;
	t->c_cflag |= CREAD;
	t->c_iflag &= ~(IGNBRK | INLCR | IGNCR | IXOFF | IUCLC | IXANY);
	t->c_iflag |= BRKINT | ICRNL | IMAXBEL;
	t->c_oflag &= ~(OLCUC | OCRNL | ONOCR | ONLRET | TABDLY);
	t->c_oflag |= OPOST | ONLCR;
	t->c_lflag &= ~(ECHONL | NOFLSH | TOSTOP | ECHOPRT);
	t->c_lflag |= ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE;
	for (i = 0; i < sizeof ccs / sizeof *ccs; i++)
		t->c_cc[ccs[i].index] = ccs[i].sane;
	t->c_cc[VMIN] = 1;
	t->c_cc[VTIME] = 0;
}

static void raw(struct termios *t, int on)
{
	if (on) {
		t->c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
		t->c_oflag &= ~OPOST;
		t->c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
		t->c_cflag = (t->c_cflag & ~(CSIZE | PARENB)) | CS8;
		t->c_cc[VMIN] = 1;
		t->c_cc[VTIME] = 0;
	} else {
		t->c_iflag |= BRKINT | ICRNL | IXON;
		t->c_oflag |= OPOST;
		t->c_lflag |= ISIG | ICANON;
	}
}

static int bad(const char *a)
{
	fprintf(stderr, "stty: invalid argument '%s'\n", a);
	return 1;
}

int main(int argc, char **argv)
{
	struct termios t, old;
	struct winsize ws;
	int fd = 0, i = 1, all = 0, save = 0;
	const char *dev = "standard input";
	if (i + 1 < argc && (!strcmp(argv[i], "-F") || !strcmp(argv[i], "-f"))) {
		dev = argv[i + 1];
		if ((fd = open(dev, O_RDONLY | O_NONBLOCK | O_NOCTTY)) < 0) {
			fprintf(stderr, "stty: %s: %s\n", argv[i + 1], strerror(errno));
			return 1;
		}
		i += 2;
	} else if (i < argc && !strncmp(argv[i], "--file=", 7)) {
		dev = argv[i] + 7;
		if ((fd = open(dev, O_RDONLY | O_NONBLOCK | O_NOCTTY)) < 0) {
			fprintf(stderr, "stty: %s: %s\n", argv[i] + 7, strerror(errno));
			return 1;
		}
		i++;
	}
	if (tcgetattr(fd, &t) < 0) {
		fprintf(stderr, "stty: %s: %s\n", dev, strerror(errno));
		return 1;
	}
	old = t;
	for (; i < argc && (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--all") || !strcmp(argv[i], "-g") || !strcmp(argv[i], "--save")); i++) {
		if (argv[i][1] == 'a' || argv[i][2] == 'a')
			all = 1;
		else
			save = 1;
	}
	if (i == argc) {
		if (save) {
			int k;
			printf("%x:%x:%x:%x", t.c_iflag, t.c_oflag, t.c_cflag, t.c_lflag);
			for (k = 0; k < NCCS; k++)
				printf(":%x", t.c_cc[k]);
			putchar('\n');
		} else
			show(fd, &t);
		(void)all;
		return 0;
	}
	for (; i < argc; i++) {
		const char *a = argv[i];
		int neg = *a == '-';
		size_t k;
		char *end;
		const char *name = neg ? a + 1 : a;
		if (strchr(a, ':') && isxdigit((unsigned char)*a)) {
			unsigned long v[4 + NCCS];
			int n = 0;
			const char *p = a;
			while (n < 4 + NCCS) {
				v[n++] = strtoul(p, &end, 16);
				if (*end != ':')
					break;
				p = end + 1;
			}
			if (n != 4 + NCCS || *end)
				return bad(a);
			t.c_iflag = (unsigned)v[0];
			t.c_oflag = (unsigned)v[1];
			t.c_cflag = (unsigned)v[2];
			t.c_lflag = (unsigned)v[3];
			for (n = 0; n < NCCS; n++)
				t.c_cc[n] = (unsigned char)v[4 + n];
			continue;
		}
		for (k = 0; k < sizeof flags / sizeof *flags; k++)
			if (!strcmp(name, flags[k].name))
				break;
		if (k < sizeof flags / sizeof *flags) {
			unsigned *f = field(&t, flags[k].field);
			if (flags[k].mask) {
				if (neg)
					return bad(a);
				*f = (*f & ~flags[k].mask) | flags[k].bit;
			} else if (neg)
				*f &= ~flags[k].bit;
			else
				*f |= flags[k].bit;
			continue;
		}
		for (k = 0; k < sizeof ccs / sizeof *ccs; k++)
			if (!strcmp(a, ccs[k].name))
				break;
		if (k < sizeof ccs / sizeof *ccs) {
			if (++i >= argc || parse_cc(argv[i], &t.c_cc[ccs[k].index]))
				return bad(i < argc ? argv[i] : a);
			continue;
		}
		if (!strcmp(a, "sane"))
			sane(&t);
		else if (!strcmp(a, "raw") || !strcmp(a, "-cooked"))
			raw(&t, 1);
		else if (!strcmp(a, "-raw") || !strcmp(a, "cooked"))
			raw(&t, 0);
		else if (!strcmp(a, "cbreak"))
			t.c_lflag &= ~ICANON;
		else if (!strcmp(a, "-cbreak"))
			t.c_lflag |= ICANON;
		else if (!strcmp(a, "ek")) {
			t.c_cc[VERASE] = 127;
			t.c_cc[VKILL] = 21;
		} else if (!strcmp(a, "tabs"))
			t.c_oflag &= ~TABDLY;
		else if (!strcmp(a, "-tabs"))
			t.c_oflag |= XTABS;
		else if (!strcmp(a, "min") || !strcmp(a, "time")) {
			if (++i >= argc)
				return bad(a);
			t.c_cc[a[0] == 'm' ? VMIN : VTIME] = (unsigned char)atoi(argv[i]);
		} else if (!strcmp(a, "size") || !strcmp(a, "speed")) {
			if (a[1] == 'i') {
				if (ioctl(fd, TIOCGWINSZ, &ws) < 0)
					return bad(a);
				printf("%d %d\n", ws.ws_row, ws.ws_col);
			} else
				printf("%u\n", speed_of(&t));
		} else if (!strcmp(a, "rows") || !strcmp(a, "cols") || !strcmp(a, "columns")) {
			if (++i >= argc || ioctl(fd, TIOCGWINSZ, &ws) < 0)
				return bad(a);
			if (a[0] == 'r')
				ws.ws_row = (unsigned short)atoi(argv[i]);
			else
				ws.ws_col = (unsigned short)atoi(argv[i]);
			if (ioctl(fd, TIOCSWINSZ, &ws) < 0) {
				fprintf(stderr, "stty: %s\n", strerror(errno));
				return 1;
			}
		} else {
			unsigned long sp = strtoul(a, &end, 10);
			if (*end || end == a)
				return bad(a);
			for (k = 0; k < sizeof speeds / sizeof *speeds; k++)
				if (speeds[k][0] == sp)
					break;
			if (k == sizeof speeds / sizeof *speeds)
				return bad(a);
			t.c_cflag = (t.c_cflag & ~CBAUD) | speeds[k][1];
		}
	}
	if (memcmp(&t, &old, sizeof t) && tcsetattr(fd, TCSADRAIN, &t) < 0) {
		fprintf(stderr, "stty: %s\n", strerror(errno));
		return 1;
	}
	return 0;
}
