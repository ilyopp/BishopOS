#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const char *prog = "ip";
static int sock = -1;

static void die(const char *fmt, const char *arg)
{
	fflush(stdout);
	dprintf(2, "%s: ", prog);
	dprintf(2, fmt, arg);
	dprintf(2, "\n");
	exit(1);
}

static void usage(void)
{
	dprintf(2, "usage: ip link [show [dev] IFACE]\n"
		   "       ip link set [dev] IFACE up|down|mtu N\n"
		   "       ip addr [show [dev] IFACE]\n"
		   "       ip addr add|del ADDR/LEN dev IFACE\n"
		   "       ip addr flush dev IFACE\n"
		   "       ip route [show]\n"
		   "       ip route add|del default|NET/LEN [via GW] [dev IFACE]\n");
	exit(1);
}

static int s(void)
{
	if (sock < 0 && (sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0)
		die("socket: %s", strerror(errno));
	return sock;
}

static int req(unsigned long op, const char *name, struct ifreq *r)
{
	memset(r->ifr_name, 0, IFNAMSIZ);
	strncpy(r->ifr_name, name, IFNAMSIZ - 1);
	return ioctl(s(), op, r);
}

static int prefix_len(uint32_t mask)
{
	int n = 0;
	mask = ntohl(mask);
	while (mask & 0x80000000u) {
		n++;
		mask <<= 1;
	}
	return n;
}

static uint32_t len_mask(int n)
{
	return htonl(n ? 0xffffffffu << (32 - n) : 0);
}

static void parse_prefix(const char *arg, struct in_addr *a, int *len)
{
	char buf[64], *slash, *end;
	if (strlen(arg) >= sizeof buf)
		die("invalid address \"%s\"", arg);
	strcpy(buf, arg);
	slash = strchr(buf, '/');
	*len = 32;
	if (slash) {
		*slash++ = 0;
		*len = strtol(slash, &end, 10);
		if (*end || !*slash || *len < 0 || *len > 32)
			die("invalid prefix length in \"%s\"", arg);
	}
	if (inet_pton(AF_INET, buf, a) != 1)
		die("invalid address \"%s\"", arg);
}

static char *sysfs(const char *ifname, const char *what, char *buf, size_t size)
{
	char path[128];
	FILE *f;
	snprintf(path, sizeof path, "/sys/class/net/%s/%s", ifname, what);
	buf[0] = 0;
	if ((f = fopen(path, "r"))) {
		if (fgets(buf, size, f))
			buf[strcspn(buf, "\n")] = 0;
		fclose(f);
	}
	return buf;
}

struct iface {
	char name[IFNAMSIZ];
	int index;
};

static int by_index(const void *a, const void *b)
{
	return ((const struct iface *)a)->index - ((const struct iface *)b)->index;
}

static int list_ifaces(struct iface *v, int max)
{
	DIR *d = opendir("/sys/class/net");
	struct dirent *e;
	int n = 0;
	char buf[32];
	if (!d)
		die("/sys/class/net: %s", strerror(errno));
	while ((e = readdir(d)) && n < max) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= IFNAMSIZ)
			continue;
		strcpy(v[n].name, e->d_name);
		v[n].index = atoi(sysfs(e->d_name, "ifindex", buf, sizeof buf));
		n++;
	}
	closedir(d);
	qsort(v, n, sizeof *v, by_index);
	return n;
}

static void show(const char *name, int index, int with_addr)
{
	static const struct {
		int bit;
		const char *name;
	} flag_names[] = { { IFF_LOOPBACK, "LOOPBACK" }, { IFF_BROADCAST, "BROADCAST" }, { IFF_POINTOPOINT, "POINTOPOINT" },
			   { IFF_MULTICAST, "MULTICAST" }, { IFF_NOARP, "NOARP" },	     { IFF_PROMISC, "PROMISC" },
			   { IFF_UP, "UP" },		   { IFF_LOWER_UP, "LOWER_UP" } };
	struct ifreq r;
	char mac[64], state[32], carrier[8];
	unsigned flags;
	int mtu, i, first = 1;
	size_t k;
	if (req(SIOCGIFFLAGS, name, &r) < 0)
		die("Device \"%s\" does not exist.", name);
	flags = (unsigned short)r.ifr_flags;
	if ((flags & IFF_UP) && !strcmp(sysfs(name, "carrier", carrier, sizeof carrier), "1"))
		flags |= IFF_LOWER_UP;
	mtu = req(SIOCGIFMTU, name, &r) < 0 ? 0 : r.ifr_mtu;
	printf("%d: %s: <", index, name);
	for (k = 0; k < sizeof flag_names / sizeof *flag_names; k++)
		if (flags & flag_names[k].bit) {
			printf("%s%s", first ? "" : ",", flag_names[k].name);
			first = 0;
		}
	sysfs(name, "operstate", state, sizeof state);
	for (i = 0; state[i]; i++)
		state[i] = state[i] >= 'a' && state[i] <= 'z' ? state[i] - 32 : state[i];
	printf("> mtu %d state %s\n", mtu, state[0] ? state : "UNKNOWN");
	sysfs(name, "address", mac, sizeof mac);
	if (flags & IFF_LOOPBACK)
		printf("    link/loopback %s\n", mac[0] ? mac : "00:00:00:00:00:00");
	else
		printf("    link/ether %s\n", mac[0] ? mac : "00:00:00:00:00:00");
	if (with_addr && req(SIOCGIFADDR, name, &r) == 0) {
		struct in_addr a = ((struct sockaddr_in *)&r.ifr_addr)->sin_addr, b;
		char as[INET_ADDRSTRLEN], bs[INET_ADDRSTRLEN];
		int len = req(SIOCGIFNETMASK, name, &r) == 0 ? prefix_len(((struct sockaddr_in *)&r.ifr_netmask)->sin_addr.s_addr) : 32;
		inet_ntop(AF_INET, &a, as, sizeof as);
		printf("    inet %s/%d", as, len);
		if ((flags & IFF_BROADCAST) && req(SIOCGIFBRDADDR, name, &r) == 0 &&
		    (b = ((struct sockaddr_in *)&r.ifr_broadaddr)->sin_addr).s_addr) {
			inet_ntop(AF_INET, &b, bs, sizeof bs);
			printf(" brd %s", bs);
		}
		printf(" scope %s %s\n", flags & IFF_LOOPBACK ? "host" : "global", name);
	}
}

static void show_all(int argc, char **argv, int with_addr)
{
	struct iface v[64];
	int n, i;
	const char *only = NULL;
	if (argc > 0 && !strcmp(argv[0], "show")) {
		argc--;
		argv++;
	}
	if (argc > 0 && !strcmp(argv[0], "dev")) {
		argc--;
		argv++;
	}
	if (argc > 1)
		usage();
	if (argc == 1)
		only = argv[0];
	n = list_ifaces(v, 64);
	for (i = 0; i < n; i++)
		if (!only || !strcmp(only, v[i].name))
			show(v[i].name, v[i].index, with_addr);
	if (only) {
		for (i = 0; i < n && strcmp(only, v[i].name); i++)
			;
		if (i == n)
			die("Device \"%s\" does not exist.", only);
	}
}

static void set_addr(unsigned long op, const char *dev, struct in_addr a, const char *what)
{
	struct ifreq r;
	struct sockaddr_in *sa = (struct sockaddr_in *)&r.ifr_addr;
	memset(&r, 0, sizeof r);
	sa->sin_family = AF_INET;
	sa->sin_addr = a;
	if (req(op, dev, &r) < 0)
		die(what, strerror(errno));
}

static void cmd_link(int argc, char **argv)
{
	struct ifreq r;
	const char *dev;
	int i;
	if (!argc || !strcmp(argv[0], "show") || !strcmp(argv[0], "list")) {
		show_all(argc, argv, 0);
		return;
	}
	if (strcmp(argv[0], "set") || argc < 3)
		usage();
	i = 1;
	if (!strcmp(argv[i], "dev"))
		i++;
	if (i >= argc)
		usage();
	dev = argv[i++];
	if (req(SIOCGIFFLAGS, dev, &r) < 0)
		die("Cannot find device \"%s\"", dev);
	for (; i < argc; i++) {
		if (!strcmp(argv[i], "up") || !strcmp(argv[i], "down")) {
			if (argv[i][0] == 'u')
				r.ifr_flags |= IFF_UP;
			else
				r.ifr_flags &= ~IFF_UP;
			if (req(SIOCSIFFLAGS, dev, &r) < 0)
				die("SIOCSIFFLAGS: %s", strerror(errno));
		} else if (!strcmp(argv[i], "mtu") && i + 1 < argc) {
			struct ifreq m;
			m.ifr_mtu = atoi(argv[++i]);
			if (req(SIOCSIFMTU, dev, &m) < 0)
				die("SIOCSIFMTU: %s", strerror(errno));
		} else {
			usage();
		}
	}
}

static void cmd_addr(int argc, char **argv)
{
	struct in_addr a, m, b;
	const char *dev = NULL, *addr = NULL;
	int len, i;
	if (!argc || !strcmp(argv[0], "show") || !strcmp(argv[0], "list")) {
		show_all(argc, argv, 1);
		return;
	}
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "dev") && i + 1 < argc)
			dev = argv[++i];
		else if (!strcmp(argv[i], "brd") && i + 1 < argc)
			i++;
		else if (!addr && strcmp(argv[0], "flush"))
			addr = argv[i];
		else
			usage();
	}
	if (!dev)
		die("%s", "Not enough information: \"dev\" argument is required.");
	if (!strcmp(argv[0], "del") || !strcmp(argv[0], "delete")) {
		struct ifreq r;
		if (!addr)
			usage();
		parse_prefix(addr, &a, &len);
		if (req(SIOCGIFADDR, dev, &r) < 0 || ((struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr != a.s_addr)
			die("RTNETLINK answers: %s", "Cannot assign requested address");
	}
	if (!strcmp(argv[0], "flush") || !strcmp(argv[0], "del") || !strcmp(argv[0], "delete")) {
		a.s_addr = 0;
		set_addr(SIOCSIFADDR, dev, a, "SIOCSIFADDR: %s");
		return;
	}
	if (strcmp(argv[0], "add") || !addr)
		usage();
	parse_prefix(addr, &a, &len);
	m.s_addr = len_mask(len);
	b.s_addr = a.s_addr | ~m.s_addr;
	set_addr(SIOCSIFADDR, dev, a, "SIOCSIFADDR: %s");
	set_addr(SIOCSIFNETMASK, dev, m, "SIOCSIFNETMASK: %s");
	if (len < 31)
		set_addr(SIOCSIFBRDADDR, dev, b, "SIOCSIFBRDADDR: %s");
}

static void route_show(void)
{
	FILE *f = fopen("/proc/net/route", "r");
	char line[256], dev[IFNAMSIZ + 1];
	unsigned dst, gw, flags, mask, metric;
	if (!f)
		die("/proc/net/route: %s", strerror(errno));
	if (!fgets(line, sizeof line, f)) {
		fclose(f);
		return;
	}
	while (fgets(line, sizeof line, f)) {
		struct in_addr d, g;
		char ds[INET_ADDRSTRLEN], gs[INET_ADDRSTRLEN];
		char *f[8], *save = NULL;
		int n = 0;
		for (f[n] = strtok_r(line, " \t\n", &save); f[n] && n < 7; f[n] = strtok_r(NULL, " \t\n", &save))
			n++;
		if (n < 8 && !f[n])
			continue;
		if (strlen(f[0]) > IFNAMSIZ)
			continue;
		strcpy(dev, f[0]);
		dst = strtoul(f[1], NULL, 16);
		gw = strtoul(f[2], NULL, 16);
		flags = strtoul(f[3], NULL, 16);
		metric = strtoul(f[6], NULL, 10);
		mask = strtoul(f[7], NULL, 16);
		if (!(flags & RTF_UP))
			continue;
		d.s_addr = dst;
		g.s_addr = gw;
		inet_ntop(AF_INET, &d, ds, sizeof ds);
		inet_ntop(AF_INET, &g, gs, sizeof gs);
		if (!mask && !dst)
			printf("default");
		else
			printf("%s/%d", ds, prefix_len(mask));
		if (flags & RTF_GATEWAY)
			printf(" via %s", gs);
		printf(" dev %s", dev);
		if (!(flags & RTF_GATEWAY))
			printf(" scope link");
		if (metric)
			printf(" metric %u", metric);
		printf("\n");
	}
	fclose(f);
}

static void cmd_route(int argc, char **argv)
{
	struct rtentry rt;
	struct sockaddr_in *dst = (struct sockaddr_in *)&rt.rt_dst, *gw = (struct sockaddr_in *)&rt.rt_gateway,
			   *mask = (struct sockaddr_in *)&rt.rt_genmask;
	struct in_addr a;
	int len = 0, i, add;
	char *dev = NULL;
	if (!argc || !strcmp(argv[0], "show") || !strcmp(argv[0], "list")) {
		route_show();
		return;
	}
	add = !strcmp(argv[0], "add");
	if ((!add && strcmp(argv[0], "del") && strcmp(argv[0], "delete")) || argc < 2)
		usage();
	memset(&rt, 0, sizeof rt);
	dst->sin_family = gw->sin_family = mask->sin_family = AF_INET;
	rt.rt_flags = RTF_UP;
	if (strcmp(argv[1], "default")) {
		parse_prefix(argv[1], &a, &len);
		dst->sin_addr.s_addr = a.s_addr & len_mask(len);
		mask->sin_addr.s_addr = len_mask(len);
		if (len == 32)
			rt.rt_flags |= RTF_HOST;
	}
	for (i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "via") && i + 1 < argc) {
			if (inet_pton(AF_INET, argv[++i], &gw->sin_addr) != 1)
				die("invalid gateway \"%s\"", argv[i]);
			rt.rt_flags |= RTF_GATEWAY;
		} else if (!strcmp(argv[i], "dev") && i + 1 < argc) {
			dev = argv[++i];
		} else if (!strcmp(argv[i], "metric") && i + 1 < argc) {
			rt.rt_metric = atoi(argv[++i]) + 1;
		} else {
			usage();
		}
	}
	rt.rt_dev = dev;
	if (ioctl(s(), add ? SIOCADDRT : SIOCDELRT, &rt) < 0)
		die("RTNETLINK answers: %s", strerror(errno));
}

int main(int argc, char **argv)
{
	const char *obj;
	if (argc < 2)
		usage();
	obj = argv[1];
	if (!strcmp(obj, "link") || !strcmp(obj, "l"))
		cmd_link(argc - 2, argv + 2);
	else if (!strcmp(obj, "addr") || !strcmp(obj, "address") || !strcmp(obj, "a"))
		cmd_addr(argc - 2, argv + 2);
	else if (!strcmp(obj, "route") || !strcmp(obj, "r"))
		cmd_route(argc - 2, argv + 2);
	else {
		dprintf(2, "Object \"%s\" is unknown, try \"ip help\".\n", obj);
		return 1;
	}
	return 0;
}
