#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static struct termios before;
static int raw, master;

static void restore(void)
{
	if (raw)
		tcsetattr(0, TCSADRAIN, &before);
	raw = 0;
}

static void fatal(const char *what)
{
	int e = errno;
	restore();
	fprintf(stderr, "script: %s: %s\n", what, strerror(e));
	exit(1);
}

static void resized(int sig)
{
	struct winsize w;
	int e = errno;
	(void)sig;
	if (!ioctl(0, TIOCGWINSZ, &w))
		ioctl(master, TIOCSWINSZ, &w);
	errno = e;
}

static void all(int fd, const char *p, size_t n, const char *what)
{
	while (n) {
		ssize_t k = write(fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0)
			fatal(what);
		p += k;
		n -= k;
	}
}

static void note(int fd, const char *what, const char *more)
{
	char text[256], date[64];
	time_t t = time(NULL);
	strftime(date, sizeof date, "%Y-%m-%d %H:%M:%S%z", localtime(&t));
	snprintf(text, sizeof text, "Script %s on %s%s\n", what, date, more);
	all(fd, text, strlen(text), "log");
}

int main(int argc, char **argv)
{
	const char *command = NULL, *file = "typescript", *shell = getenv("SHELL");
	int c, log, unlock = 0, number, status = 0, add = 0, quiet = 0, code = 0, input = 1;
	char slave[32], buf[8192], end[64];
	struct sigaction sa = { 0 };
	struct termios t;
	struct winsize w;
	pid_t pid;
	while ((c = getopt(argc, argv, "ac:eq")) != -1)
		switch (c) {
		case 'a': add = 1; break;
		case 'c': command = optarg; break;
		case 'e': code = 1; break;
		case 'q': quiet = 1; break;
		default: goto usage;
		}
	if (argc - optind > 1)
		goto usage;
	if (optind < argc)
		file = argv[optind];
	if (!shell || !*shell)
		shell = "/bin/sh";
	log = open(file, O_WRONLY | O_CREAT | O_CLOEXEC | (add ? O_APPEND : O_TRUNC) | (optind < argc ? 0 : O_NOFOLLOW), 0666);
	if (log < 0)
		fatal(file);
	master = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (master < 0 || ioctl(master, TIOCSPTLCK, &unlock) || ioctl(master, TIOCGPTN, &number))
		fatal("/dev/ptmx");
	snprintf(slave, sizeof slave, "/dev/pts/%d", number);
	if (!quiet) {
		printf("Script started, output log file is '%s'.\n", file);
		fflush(stdout);
	}
	note(log, "started", "");
	raw = !tcgetattr(0, &before);
	pid = fork();
	if (pid < 0)
		fatal("fork");
	if (!pid) {
		int fd;
		setsid();
		fd = open(slave, O_RDWR);
		if (fd < 0)
			fatal(slave);
		ioctl(fd, TIOCSCTTY, 0);
		if (raw) {
			tcsetattr(fd, TCSANOW, &before);
			if (!ioctl(0, TIOCGWINSZ, &w))
				ioctl(fd, TIOCSWINSZ, &w);
		}
		raw = 0;
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
		{
			char *args[] = { (char *)shell, command ? "-c" : "-i", (char *)command, NULL };
			execvp(shell, args);
		}
		fatal(shell);
	}
	if (raw) {
		t = before;
		t.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
		t.c_oflag &= ~OPOST;
		t.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		tcsetattr(0, TCSADRAIN, &t);
		sa.sa_handler = resized;
		sigaction(SIGWINCH, &sa, NULL);
	}
	for (;;) {
		struct pollfd p[2] = { { master, POLLIN, 0 }, { input ? 0 : -1, POLLIN, 0 } };
		ssize_t n;
		if (poll(p, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			fatal("poll");
		}
		if (p[0].revents) {
			n = read(master, buf, sizeof buf);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				break;
			all(1, buf, n, "output");
			all(log, buf, n, file);
		}
		if (p[1].revents) {
			n = read(0, buf, sizeof buf);
			if (n > 0) {
				all(master, buf, n, "terminal");
			} else if (!n || errno != EINTR) {
				input = 0;
				all(master, "\004", 1, "terminal");
			}
		}
	}
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	restore();
	status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
	snprintf(end, sizeof end, " [COMMAND_EXIT_CODE=\"%d\"]", status);
	note(log, "done", end);
	if (close(log))
		fatal(file);
	if (!quiet)
		puts("Script done.");
	return code ? status : 0;
usage:
	fprintf(stderr, "usage: script [-aeq] [-c COMMAND] [FILE]\n");
	return 1;
}
