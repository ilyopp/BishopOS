#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netpacket.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define DISCOVER 1
#define OFFER 2
#define REQUEST 3
#define ACK 5
#define NAK 6

struct lease {
	struct in_addr addr, mask, router, server, dns[3];
	int ndns, have_mask, have_router;
	unsigned secs;
};

static const char *prog = "dhcp", *dev;
static int ifindex, quiet, daemonized, raw = -1, sock = -1;
static unsigned char mac[6];
static uint32_t xid;

static void die(const char *what, const char *why)
{
	dprintf(2, "%s: %s: %s\n", prog, what, why);
	exit(1);
}

static void say(const char *fmt, const char *a, const char *b, const char *c, unsigned d)
{
	if (!quiet) {
		printf(fmt, prog, dev, a, b, c, d);
		fflush(stdout);
	}
}

static long now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int ifreq(unsigned long op, struct ifreq *r)
{
	memset(r->ifr_name, 0, IFNAMSIZ);
	strncpy(r->ifr_name, dev, IFNAMSIZ - 1);
	return ioctl(sock, op, r);
}

static void set_in(unsigned long op, struct in_addr a, const char *what)
{
	struct ifreq r;
	struct sockaddr_in *sa = (struct sockaddr_in *)&r.ifr_addr;
	memset(&r, 0, sizeof r);
	sa->sin_family = AF_INET;
	sa->sin_addr = a;
	if (ifreq(op, &r) < 0)
		dprintf(2, "%s: %s: %s: %s\n", prog, dev, what, strerror(errno));
}

static void setup(void)
{
	struct ifreq r;
	struct sockaddr_ll ll;
	sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (sock < 0)
		die("socket", strerror(errno));
	if (strlen(dev) >= IFNAMSIZ || ifreq(SIOCGIFINDEX, &r) < 0)
		die(dev, "no such interface");
	ifindex = r.ifr_ifindex;
	if (ifreq(SIOCGIFHWADDR, &r) < 0)
		die(dev, strerror(errno));
	memcpy(mac, r.ifr_hwaddr.sa_data, 6);
	if (ifreq(SIOCGIFFLAGS, &r) == 0 && !(r.ifr_flags & IFF_UP)) {
		r.ifr_flags |= IFF_UP;
		if (ifreq(SIOCSIFFLAGS, &r) < 0)
			die(dev, strerror(errno));
	}
	raw = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, htons(ETH_P_IP));
	if (raw < 0)
		die("packet socket", strerror(errno));
	memset(&ll, 0, sizeof ll);
	ll.sll_family = AF_PACKET;
	ll.sll_protocol = htons(ETH_P_IP);
	ll.sll_ifindex = ifindex;
	if (bind(raw, (struct sockaddr *)&ll, sizeof ll) < 0)
		die("bind", strerror(errno));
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

static void send_msg(int type, const struct lease *l, int renew)
{
	unsigned char pkt[28 + 300], *b = pkt + 28, *o;
	struct sockaddr_ll to;
	int len, ip_len;
	unsigned short c;
	memset(pkt, 0, sizeof pkt);
	b[0] = 1;
	b[1] = 1;
	b[2] = 6;
	memcpy(b + 4, &xid, 4);
	if (!renew)
		b[10] = 0x80;
	if (renew)
		memcpy(b + 12, &l->addr, 4);
	memcpy(b + 28, mac, 6);
	b[236] = 99;
	b[237] = 130;
	b[238] = 83;
	b[239] = 99;
	o = b + 240;
	*o++ = 53;
	*o++ = 1;
	*o++ = type;
	*o++ = 61;
	*o++ = 7;
	*o++ = 1;
	memcpy(o, mac, 6);
	o += 6;
	if (type == REQUEST && !renew) {
		*o++ = 50;
		*o++ = 4;
		memcpy(o, &l->addr, 4);
		o += 4;
		*o++ = 54;
		*o++ = 4;
		memcpy(o, &l->server, 4);
		o += 4;
	}
	*o++ = 55;
	*o++ = 4;
	*o++ = 1;
	*o++ = 3;
	*o++ = 6;
	*o++ = 51;
	*o++ = 255;
	len = o - b;
	if (len < 300)
		len = 300;
	ip_len = 28 + len;
	pkt[0] = 0x45;
	pkt[2] = ip_len >> 8;
	pkt[3] = ip_len;
	pkt[8] = 64;
	pkt[9] = 17;
	if (renew)
		memcpy(pkt + 12, &l->addr, 4);
	memset(pkt + 16, 0xff, 4);
	c = csum(pkt, 20);
	pkt[10] = c >> 8;
	pkt[11] = c;
	pkt[21] = 68;
	pkt[23] = 67;
	pkt[24] = (8 + len) >> 8;
	pkt[25] = 8 + len;
	memset(&to, 0, sizeof to);
	to.sll_family = AF_PACKET;
	to.sll_protocol = htons(ETH_P_IP);
	to.sll_ifindex = ifindex;
	to.sll_halen = 6;
	memset(to.sll_addr, 0xff, 6);
	if (sendto(raw, pkt, ip_len, 0, (struct sockaddr *)&to, sizeof to) < 0)
		dprintf(2, "%s: %s: send: %s\n", prog, dev, strerror(errno));
}

static int usable(struct in_addr a)
{
	uint32_t h = ntohl(a.s_addr);
	return h && h != 0xffffffffu && h >> 24 != 127 && h >> 28 < 14;
}

static int parse(const unsigned char *p, int n, struct lease *l)
{
	const unsigned char *b, *o, *end;
	int ihl, type = 0, udp_len;
	if (n < 20 || (p[0] >> 4) != 4 || p[9] != 17)
		return 0;
	ihl = (p[0] & 15) * 4;
	if (ihl < 20 || n < ihl + 8 || (p[ihl + 2] << 8 | p[ihl + 3]) != 68 || (p[ihl] << 8 | p[ihl + 1]) != 67)
		return 0;
	udp_len = p[ihl + 4] << 8 | p[ihl + 5];
	if (udp_len < 8 || ihl + udp_len > n)
		return 0;
	b = p + ihl + 8;
	end = b + udp_len - 8;
	if (end - b < 240 || b[0] != 2 || memcmp(b + 4, &xid, 4) || memcmp(b + 28, mac, 6) ||
	    memcmp(b + 236, "\x63\x82\x53\x63", 4))
		return 0;
	memset(l, 0, sizeof *l);
	memcpy(&l->addr, b + 16, 4);
	l->secs = 3600;
	for (o = b + 240; o < end && *o != 255;) {
		int code = *o, len;
		if (!code) {
			o++;
			continue;
		}
		if (end - o < 2 || end - o - 2 < o[1])
			break;
		len = o[1];
		o += 2;
		if (code == 53 && len >= 1)
			type = o[0];
		else if (code == 1 && len == 4) {
			memcpy(&l->mask, o, 4);
			l->have_mask = 1;
		} else if (code == 3 && len >= 4) {
			memcpy(&l->router, o, 4);
			l->have_router = 1;
		} else if (code == 6)
			for (l->ndns = 0; l->ndns < 3 && (l->ndns + 1) * 4 <= len; l->ndns++)
				memcpy(&l->dns[l->ndns], o + 4 * l->ndns, 4);
		else if (code == 51 && len == 4)
			l->secs = (unsigned)o[0] << 24 | o[1] << 16 | o[2] << 8 | o[3];
		else if (code == 54 && len == 4)
			memcpy(&l->server, o, 4);
		o += len;
	}
	if (type != NAK && !usable(l->addr))
		return 0;
	if (l->have_mask) {
		uint32_t m = ntohl(l->mask.s_addr);
		if (!m || (~m & (~m + 1)))
			l->have_mask = 0;
	}
	if (l->have_router && !usable(l->router))
		l->have_router = 0;
	{
		int i, k = 0;
		for (i = 0; i < l->ndns; i++)
			if (usable(l->dns[i]))
				l->dns[k++] = l->dns[i];
		l->ndns = k;
	}
	if (l->secs < 120)
		l->secs = 120;
	return type;
}

static int wait_for(int want, struct lease *l, int ms)
{
	unsigned char buf[1600];
	long end = now() + ms;
	for (;;) {
		struct pollfd p = { raw, POLLIN, 0 };
		long left = end - now();
		int n, t;
		if (left <= 0 || poll(&p, 1, left) <= 0)
			return 0;
		n = recv(raw, buf, sizeof buf, 0);
		if (n <= 0)
			continue;
		t = parse(buf, n, l);
		if (t == want || (want == ACK && t == NAK))
			return t;
	}
}

static void new_xid(void)
{
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0 || read(fd, &xid, 4) != 4)
		xid = (uint32_t)(now() ^ getpid() << 16);
	if (fd >= 0)
		close(fd);
}

static int acquire(struct lease *l, int tries)
{
	int i, t;
	struct lease offer;
	for (i = 0; i < tries; i++) {
		new_xid();
		send_msg(DISCOVER, NULL, 0);
		if (wait_for(OFFER, &offer, 2000 << (i < 3 ? i : 3)) != OFFER)
			continue;
		send_msg(REQUEST, &offer, 0);
		t = wait_for(ACK, l, 3000);
		if (t == ACK) {
			if (!l->server.s_addr)
				l->server = offer.server;
			return 1;
		}
	}
	return 0;
}

static int renew(struct lease *l)
{
	struct lease fresh;
	int t;
	new_xid();
	send_msg(REQUEST, l, 1);
	t = wait_for(ACK, &fresh, 4000);
	if (t != ACK)
		return t == NAK ? -1 : 0;
	if (!fresh.server.s_addr)
		fresh.server = l->server;
	*l = fresh;
	return 1;
}

static void write_resolv(const struct lease *l)
{
	char tmp[] = "/etc/.resolv.conf.tmp";
	int fd, i;
	if (!l->ndns)
		return;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return;
	for (i = 0; i < l->ndns; i++)
		dprintf(fd, "nameserver %s\n", inet_ntoa(l->dns[i]));
	if (fsync(fd) < 0 || close(fd) < 0 || rename(tmp, "/etc/resolv.conf") < 0)
		unlink(tmp);
}

static void apply(struct lease *l)
{
	struct rtentry rt;
	struct sockaddr_in *sa;
	struct in_addr mask, brd;
	char a[16], m[16], r[16];
	if (!l->have_mask) {
		unsigned top = ntohl(l->addr.s_addr) >> 24;
		l->mask.s_addr = htonl(top < 128 ? 0xff000000 : top < 192 ? 0xffff0000 : 0xffffff00);
	}
	mask = l->mask;
	brd.s_addr = l->addr.s_addr | ~mask.s_addr;
	set_in(SIOCSIFADDR, l->addr, "address");
	set_in(SIOCSIFNETMASK, mask, "netmask");
	set_in(SIOCSIFBRDADDR, brd, "broadcast");
	if (l->have_router) {
		memset(&rt, 0, sizeof rt);
		sa = (struct sockaddr_in *)&rt.rt_dst;
		sa->sin_family = AF_INET;
		((struct sockaddr_in *)&rt.rt_genmask)->sin_family = AF_INET;
		sa = (struct sockaddr_in *)&rt.rt_gateway;
		sa->sin_family = AF_INET;
		sa->sin_addr = l->router;
		rt.rt_flags = RTF_UP | RTF_GATEWAY;
		rt.rt_dev = (char *)dev;
		while (ioctl(sock, SIOCDELRT, &rt) == 0)
			;
		if (ioctl(sock, SIOCADDRT, &rt) < 0 && errno != EEXIST)
			dprintf(2, "%s: %s: default route: %s\n", prog, dev, strerror(errno));
	}
	write_resolv(l);
	strcpy(a, inet_ntoa(l->addr));
	strcpy(m, inet_ntoa(mask));
	strcpy(r, l->have_router ? inet_ntoa(l->router) : "none");
	say("%s: %s: lease %s mask %s router %s for %us\n", a, m, r, l->secs);
}

static void background(void)
{
	pid_t pid = fork();
	int fd;
	if (pid < 0)
		die("fork", strerror(errno));
	if (pid)
		exit(0);
	setsid();
	fd = open("/dev/null", O_RDWR);
	if (fd >= 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
	quiet = daemonized = 1;
}

int main(int argc, char **argv)
{
	struct lease l;
	int bg = 0, once = 1, i;
	for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
		const char *f;
		for (f = argv[i] + 1; *f; f++)
			if (*f == 'b') {
				bg = 1;
				once = 0;
			} else if (*f == 'd')
				once = 0;
			else if (*f == 'q')
				quiet = 1;
			else {
				dprintf(2, "usage: %s [-bdq] IFACE\n", prog);
				return 1;
			}
	}
	if (i != argc - 1) {
		dprintf(2, "usage: %s [-bdq] IFACE\n", prog);
		return 1;
	}
	dev = argv[i];
	signal(SIGPIPE, SIG_IGN);
	setup();
	if (!acquire(&l, bg ? 2 : 4)) {
		if (once) {
			dprintf(2, "%s: %s: no lease\n", prog, dev);
			return 1;
		}
		if (bg) {
			say("%s: %s: no lease yet, retrying in the background\n", NULL, NULL, NULL, 0);
			background();
		}
		while (!acquire(&l, 4))
			sleep(30);
	}
	apply(&l);
	if (once)
		return 0;
	if (bg && !daemonized)
		background();
	for (;;) {
		unsigned left = l.secs, wait = left / 2;
		int r = 0;
		while (left > 60 && r == 0) {
			sleep(wait ? wait : 1);
			left -= wait;
			r = renew(&l);
			wait = left / 2;
		}
		if (r == 1) {
			apply(&l);
			continue;
		}
		while (!acquire(&l, 4))
			sleep(30);
		apply(&l);
	}
}
