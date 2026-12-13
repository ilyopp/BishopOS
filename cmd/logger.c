#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

static const char *facilities[] = { "kern", "user", "mail", "daemon", "auth", "syslog", "lpr", "news", "uucp", "cron", "authpriv", "ftp", NULL };
static const char *levels[] = { "emerg", "alert", "crit", "err", "warning", "notice", "info", "debug", NULL };

static int lookup(const char **t, const char *s)
{
	int i;
	for (i = 0; t[i]; i++)
		if (!strcmp(t[i], s))
			return i;
	if (!strcmp(s, "error"))
		return 3;
	if (!strcmp(s, "warn"))
		return 4;
	if (!strcmp(s, "panic"))
		return 0;
	if (!strncmp(s, "local", 5) && s[5] >= '0' && s[5] <= '7' && !s[6])
		return 16 + s[5] - '0';
	return -1;
}

int main(int argc, char **argv)
{
	const char *tag = getenv("USER") ? getenv("USER") : "logger";
	int pri = 1 * 8 + 5, i, also_stderr = 0, fd, len;
	char msg[2048], line[2300], stamp[32];
	struct sockaddr_un sa = { AF_UNIX, "/dev/log" };
	time_t now = time(NULL);
	struct tm tm;
	size_t m = 0;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		if (!strcmp(argv[i], "--")) {
			i++;
			break;
		}
		if (!strcmp(argv[i], "-s"))
			also_stderr = 1;
		else if (!strcmp(argv[i], "-t") && i + 1 < argc)
			tag = argv[++i];
		else if (!strcmp(argv[i], "-p") && i + 1 < argc) {
			char *spec = argv[++i], *dot = strchr(spec, '.');
			int f = 1, l;
			if (dot) {
				*dot = 0;
				f = lookup(facilities, spec);
				spec = dot + 1;
			}
			l = lookup(levels, spec);
			if (f < 0 || l < 0 || l > 7) {
				fprintf(stderr, "logger: unknown priority '%s'\n", argv[i]);
				return 1;
			}
			pri = f * 8 + l;
		} else {
			fprintf(stderr, "usage: logger [-s] [-t TAG] [-p FACILITY.LEVEL] [MESSAGE...]\n");
			return 1;
		}
	}
	if (i < argc) {
		for (; i < argc && m < sizeof msg - 1; i++)
			m += (size_t)snprintf(msg + m, sizeof msg - m, "%s%s", m ? " " : "", argv[i]);
	} else {
		if (!fgets(msg, sizeof msg, stdin))
			return 0;
		msg[strcspn(msg, "\n")] = 0;
	}
	localtime_r(&now, &tm);
	strftime(stamp, sizeof stamp, "%b %e %H:%M:%S", &tm);
	if (also_stderr)
		fprintf(stderr, "%s: %s\n", tag, msg);
	len = snprintf(line, sizeof line, "<%d>%s %s[%d]: %s", pri, stamp, tag, (int)getpid(), msg);
	if ((fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0)) >= 0 && connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0) {
		int ok = write(fd, line, (size_t)len) == len;
		close(fd);
		if (ok)
			return 0;
	}
	if ((fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC)) >= 0) {
		len = snprintf(line, sizeof line, "<%d>%s[%d]: %s\n", pri, tag, (int)getpid(), msg);
		if (write(fd, line, (size_t)len) == len) {
			close(fd);
			return 0;
		}
		close(fd);
	}
	fprintf(stderr, "logger: cannot log: %s\n", strerror(errno));
	return 1;
}
