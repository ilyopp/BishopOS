#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stop;

static void on_int(int sig)
{
	(void)sig;
	stop = 1;
}

static double ms_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static unsigned short csum(const unsigned char *p, int n)
{
	unsigned long s = 0;
	int i;
	for (i = 0; i + 1 < n; i += 2)
		s += p[i] << 8 | p[i + 1];
	if (n & 1)
		s += p[n - 1] << 8;
	while (s >> 16)
		s = (s & 0xffff) + (s >> 16);
	return ~s & 0xffff;
}

static void usage(void)
{
	dprintf(2, "usage: ping [-c COUNT] [-i SECONDS] [-W SECONDS] [-q] HOST\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct addrinfo hints = { 0 }, *res;
	struct sockaddr_in to;
	struct sigaction sa;
	long count = -1, sent = 0, got = 0;
	double interval = 1, timeout = 10, min = 1e9, max = 0, sum = 0, start;
	int fd, i, quiet = 0, e;
	unsigned short id = getpid() & 0xffff;
	char ip[16];
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		char o = argv[i][1];
		if (o == 'q' && !argv[i][2]) {
			quiet = 1;
			continue;
		}
		if ((o != 'c' && o != 'i' && o != 'W') || (!argv[i][2] && i + 1 >= argc))
			usage();
		{
			const char *v = argv[i][2] ? argv[i] + 2 : argv[++i];
			char *end;
			double d = strtod(v, &end);
			if (*end || d <= 0)
				usage();
			if (o == 'c')
				count = (long)d;
			else if (o == 'i')
				interval = d;
			else
				timeout = d;
		}
	}
	if (i != argc - 1)
		usage();
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if ((e = getaddrinfo(argv[i], NULL, &hints, &res))) {
		dprintf(2, "ping: %s: %s\n", argv[i], gai_strerror(e));
		return 2;
	}
	memcpy(&to, res->ai_addr, sizeof to);
	freeaddrinfo(res);
	inet_ntop(AF_INET, &to.sin_addr, ip, sizeof ip);
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_ICMP);
	if (fd < 0)
		fd = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMP);
	if (fd < 0) {
		dprintf(2, "ping: socket: %s\n", strerror(errno));
		return 2;
	}
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_int;
	sigaction(SIGINT, &sa, NULL);
	printf("PING %s (%s) 56(84) bytes of data.\n", argv[i], ip);
	fflush(stdout);
	start = ms_now();
	while (!stop && (count < 0 || sent < count)) {
		unsigned char pkt[64], buf[1500];
		double t0 = ms_now(), deadline;
		unsigned short c, seq = sent + 1;
		memset(pkt, 0, sizeof pkt);
		pkt[0] = 8;
		pkt[4] = id >> 8;
		pkt[5] = id;
		pkt[6] = seq >> 8;
		pkt[7] = seq;
		for (e = 8; e < 64; e++)
			pkt[e] = e;
		c = csum(pkt, 64);
		pkt[2] = c >> 8;
		pkt[3] = c;
		if (sendto(fd, pkt, sizeof pkt, 0, (struct sockaddr *)&to, sizeof to) < 0)
			dprintf(2, "ping: sendto: %s\n", strerror(errno));
		sent++;
		deadline = t0 + (count >= 0 && sent == count ? timeout * 1000 : interval * 1000);
		while (!stop) {
			struct pollfd p = { fd, POLLIN, 0 };
			struct sockaddr_in from;
			socklen_t fl = sizeof from;
			double left = deadline - ms_now();
			int n, off = 0;
			if (left <= 0 || poll(&p, 1, (int)left + 1) <= 0)
				break;
			n = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
			if (n > 0 && (buf[0] >> 4) == 4)
				off = (buf[0] & 15) * 4;
			if (n - off < 8 || buf[off] != 0 || from.sin_addr.s_addr != to.sin_addr.s_addr ||
			    (buf[off + 6] << 8 | buf[off + 7]) != seq)
				continue;
			if (off && (buf[off + 4] << 8 | buf[off + 5]) != id)
				continue;
			{
				double rtt = ms_now() - t0;
				got++;
				sum += rtt;
				if (rtt < min)
					min = rtt;
				if (rtt > max)
					max = rtt;
				if (!quiet && off)
					printf("%d bytes from %s: icmp_seq=%u ttl=%d time=%.3g ms\n", n - off, ip, seq, buf[8], rtt);
				else if (!quiet)
					printf("%d bytes from %s: icmp_seq=%u time=%.3g ms\n", n, ip, seq, rtt);
				fflush(stdout);
			}
			break;
		}
		if (stop || (count >= 0 && sent == count))
			break;
		{
			double left = deadline - ms_now();
			if (left > 0) {
				struct timespec ts = { (time_t)(left / 1000), (long)((left - (long)(left / 1000) * 1000) * 1e6) };
				nanosleep(&ts, NULL);
			}
		}
	}
	printf("\n--- %s ping statistics ---\n", argv[i]);
	printf("%ld packets transmitted, %ld received, %ld%% packet loss, time %.0fms\n", sent, got,
	       sent ? (sent - got) * 100 / sent : 0, ms_now() - start);
	if (got)
		printf("rtt min/avg/max = %.3f/%.3f/%.3f ms\n", min, sum / got, max);
	return got ? 0 : 1;
}
