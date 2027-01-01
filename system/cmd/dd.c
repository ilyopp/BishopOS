#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned long long in_full, in_part, out_full, out_part, bytes;
static struct timespec start;
static int progress, quiet;

static long long number(const char *s)
{
	char *end;
	long long v = strtoll(s, &end, 10), m = 1;
	if (end == s || v < 0)
		return -1;
	while (*end) {
		switch (*end) {
		case 'c': m = 1; break;
		case 'w': m = 2; break;
		case 'b': m = 512; break;
		case 'k': case 'K': m = 1024; break;
		case 'M': m = 1LL << 20; break;
		case 'G': m = 1LL << 30; break;
		case 'T': m = 1LL << 40; break;
		case 'x': return v * number(end + 1);
		default: return -1;
		}
		end++;
		if (*end == 'B' || (*end == 'i' && end[1] == 'B'))
			end += *end == 'B' ? 1 : 2;
		v *= m;
		m = 1;
	}
	return v;
}

static void human(double b, char *out, size_t n)
{
	static const char *u[] = { "B", "kB", "MB", "GB", "TB" };
	int i = 0;
	while (b >= 1000 && i < 4) {
		b /= 1000;
		i++;
	}
	snprintf(out, n, i ? "%.1f %s" : "%.0f %s", b, u[i]);
}

static void report(int final)
{
	struct timespec now;
	double secs;
	char a[32], r[32];
	clock_gettime(CLOCK_MONOTONIC, &now);
	secs = (now.tv_sec - start.tv_sec) + (now.tv_nsec - start.tv_nsec) / 1e9;
	human((double)bytes, a, sizeof a);
	human(secs > 0 ? bytes / secs : 0, r, sizeof r);
	if (final)
		fprintf(stderr, "%s%llu+%llu records in\n%llu+%llu records out\n", progress ? "\n" : "", in_full, in_part,
			out_full, out_part);
	fprintf(stderr, "%s%llu bytes (%s) copied, %.3f s, %s/s%s", final ? "" : "\r", bytes, a, secs, r, final ? "\n" : "");
}

static void on_usr1(int sig)
{
	(void)sig;
	report(0);
	fputc('\n', stderr);
}

static int full_write(int fd, const char *b, size_t n)
{
	while (n) {
		ssize_t w = write(fd, b, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		b += w;
		n -= w;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *in = NULL, *out = NULL;
	long long ibs = 512, obs = 512, count = -1, skip = 0, seek = 0;
	int i, ifd = 0, ofd = 1, notrunc = 0, fsync_end = 0, sync_pad = 0, noerror = 0, excl = 0;
	char *buf, *obuf;
	size_t olen = 0;
	time_t last = 0;
	for (i = 1; i < argc; i++) {
		char *eq = strchr(argv[i], '='), *v;
		if (!eq)
			goto usage;
		*eq = 0;
		v = eq + 1;
		if (!strcmp(argv[i], "if"))
			in = v;
		else if (!strcmp(argv[i], "of"))
			out = v;
		else if (!strcmp(argv[i], "bs"))
			ibs = obs = number(v);
		else if (!strcmp(argv[i], "ibs"))
			ibs = number(v);
		else if (!strcmp(argv[i], "obs"))
			obs = number(v);
		else if (!strcmp(argv[i], "count"))
			count = number(v);
		else if (!strcmp(argv[i], "skip"))
			skip = number(v);
		else if (!strcmp(argv[i], "seek"))
			seek = number(v);
		else if (!strcmp(argv[i], "status"))
			progress = !strcmp(v, "progress"), quiet = !strcmp(v, "none");
		else if (!strcmp(argv[i], "conv") || !strcmp(argv[i], "oflag") || !strcmp(argv[i], "iflag")) {
			char *tok, *save;
			for (tok = strtok_r(v, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
				if (!strcmp(tok, "notrunc"))
					notrunc = 1;
				else if (!strcmp(tok, "fsync") || !strcmp(tok, "fdatasync") || (!strcmp(tok, "sync") && argv[i][0] == 'o'))
					fsync_end = 1;
				else if (!strcmp(tok, "sync") && argv[i][0] == 'c')
					sync_pad = 1;
				else if (!strcmp(tok, "noerror"))
					noerror = 1;
				else if (!strcmp(tok, "excl"))
					excl = 1;
				else if (strcmp(tok, "nocreat") && strcmp(tok, "fullblock"))
					goto usage;
		} else
			goto usage;
	}
	if (ibs <= 0 || obs <= 0 || skip < 0 || seek < 0 || count < -1)
		goto usage;
	if (in && (ifd = open(in, O_RDONLY | O_CLOEXEC)) < 0) {
		fprintf(stderr, "dd: %s: %s\n", in, strerror(errno));
		return 1;
	}
	if (out && (ofd = open(out, O_WRONLY | O_CREAT | O_CLOEXEC | (excl ? O_EXCL : 0) | (notrunc || seek ? 0 : O_TRUNC), 0666)) < 0) {
		fprintf(stderr, "dd: %s: %s\n", out, strerror(errno));
		return 1;
	}
	if (out && seek && !notrunc)
		ftruncate(ofd, seek * obs);
	if (!(buf = malloc(ibs)) || !(obuf = malloc(obs + ibs))) {
		perror("dd");
		return 1;
	}
	if (skip && lseek(ifd, skip * ibs, SEEK_CUR) < 0)
		for (long long k = 0; k < skip; k++)
			if (read(ifd, buf, ibs) <= 0)
				break;
	if (seek && lseek(ofd, seek * obs, SEEK_CUR) < 0) {
		perror("dd: seek");
		return 1;
	}
	signal(SIGUSR1, on_usr1);
	clock_gettime(CLOCK_MONOTONIC, &start);
	while (count < 0 || (long long)(in_full + in_part) < count) {
		ssize_t n = read(ifd, buf, ibs), got = n;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "dd: reading %s: %s\n", in ? in : "standard input", strerror(errno));
			if (!noerror)
				return 1;
			got = 0;
		}
		if (n == 0)
			break;
		if (got == ibs)
			in_full++;
		else
			in_part++;
		if (sync_pad && got < ibs) {
			memset(buf + got, 0, ibs - got);
			got = ibs;
		}
		memcpy(obuf + olen, buf, got);
		olen += got;
		while ((long long)olen >= obs) {
			if (full_write(ofd, obuf, obs) < 0) {
				fprintf(stderr, "dd: writing %s: %s\n", out ? out : "standard output", strerror(errno));
				return 1;
			}
			out_full++;
			bytes += obs;
			memmove(obuf, obuf + obs, olen -= obs);
		}
		if (progress && time(NULL) != last) {
			last = time(NULL);
			report(0);
		}
	}
	if (olen) {
		if (full_write(ofd, obuf, olen) < 0) {
			fprintf(stderr, "dd: writing %s: %s\n", out ? out : "standard output", strerror(errno));
			return 1;
		}
		out_part++;
		bytes += olen;
	}
	if (fsync_end && fsync(ofd) < 0 && errno != EINVAL) {
		perror("dd: fsync");
		return 1;
	}
	if (out && close(ofd) < 0) {
		perror("dd: close");
		return 1;
	}
	if (!quiet)
		report(1);
	return 0;
usage:
	fprintf(stderr, "usage: dd [if=FILE] [of=FILE] [bs=N] [ibs=N] [obs=N] [count=N] [skip=N] [seek=N] [conv=notrunc,sync,noerror,fsync] [status=progress|none]\n");
	return 1;
}
