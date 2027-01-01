#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int fd;

static int request(unsigned long op, const char *name, struct ifreq *r)
{
	memset(r->ifr_name, 0, sizeof r->ifr_name);
	strncpy(r->ifr_name, name, IFNAMSIZ - 1);
	return ioctl(fd, op, r);
}

static void change(unsigned long op, const char *name, struct ifreq *r, const char *what)
{
	if (request(op, name, r)) {
		fprintf(stderr, "ifconfig: %s: %s: %s\n", name, what, strerror(errno));
		exit(1);
	}
}

static const char *detail(const char *name, const char *what)
{
	static char text[128];
	char path[128];
	FILE *f;
	snprintf(path, sizeof path, "/sys/class/net/%s/%s", name, what);
	strcpy(text, "0");
	if ((f = fopen(path, "r"))) {
		if (fgets(text, sizeof text, f))
			text[strcspn(text, "\n")] = 0;
		fclose(f);
	}
	return text;
}

static const char *address(unsigned long op, const char *name)
{
	struct ifreq r = { 0 };
	if (request(op, name, &r))
		return NULL;
	return inet_ntoa(((struct sockaddr_in *)&r.ifr_addr)->sin_addr);
}

static void six(const char *name)
{
	FILE *f = fopen("/proc/net/if_inet6", "r");
	char line[128];
	while (f && fgets(line, sizeof line, f)) {
		char *v[6], *save, text[INET6_ADDRSTRLEN];
		unsigned char a[16];
		unsigned long scope;
		int n = 0;
		for (char *p = strtok_r(line, " \n", &save); p && n < 6; p = strtok_r(NULL, " \n", &save))
			v[n++] = p;
		if (n < 6 || strcmp(v[5], name) || strlen(v[0]) != 32)
			continue;
		for (int i = 0; i < 16; i++) {
			char hex[3] = { v[0][2 * i], v[0][2 * i + 1], 0 };
			a[i] = strtoul(hex, NULL, 16);
		}
		scope = strtoul(v[3], NULL, 16);
		printf("        inet6 %s  prefixlen %lu  scope %s\n", inet_ntop(AF_INET6, a, text, sizeof text),
			strtoul(v[2], NULL, 16), scope == 0x20 ? "link" : scope == 0x10 ? "host" : scope == 0x40 ? "site" : "global");
	}
	if (f)
		fclose(f);
}

static void traffic(const char *name, const char *way, const char *label)
{
	static const char *const units[] = { "B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB" };
	char what[64];
	unsigned long bytes;
	double size;
	int u = 0;
	snprintf(what, sizeof what, "statistics/%s_packets", way);
	printf("        %s packets %s", label, detail(name, what));
	snprintf(what, sizeof what, "statistics/%s_bytes", way);
	size = bytes = strtoul(detail(name, what), NULL, 10);
	for (; size >= 1024; size /= 1024)
		u++;
	printf("  bytes %lu (%.1f %s)", bytes, size, units[u]);
	snprintf(what, sizeof what, "statistics/%s_errors", way);
	printf("  errors %s", detail(name, what));
	snprintf(what, sizeof what, "statistics/%s_dropped", way);
	printf("  dropped %s\n", detail(name, what));
}

static int show(const char *name, int all)
{
	static const struct { int bit; const char *name; } flags[] = { { IFF_UP, "UP" }, { IFF_BROADCAST, "BROADCAST" },
		{ IFF_LOOPBACK, "LOOPBACK" }, { IFF_POINTOPOINT, "POINTOPOINT" }, { IFF_RUNNING, "RUNNING" },
		{ IFF_NOARP, "NOARP" }, { IFF_PROMISC, "PROMISC" }, { IFF_MULTICAST, "MULTICAST" } };
	struct ifreq r = { 0 };
	const char *a;
	int on, some = 0;
	if (request(SIOCGIFFLAGS, name, &r)) {
		fprintf(stderr, "ifconfig: %s: %s\n", name, strerror(errno));
		return 1;
	}
	on = (unsigned short)r.ifr_flags;
	if (!all && !(on & IFF_UP))
		return 0;
	printf("%s: flags=%d<", name, on);
	for (size_t i = 0; i < sizeof flags / sizeof *flags; i++)
		if (on & flags[i].bit)
			printf("%s%s", some++ ? "," : "", flags[i].name);
	printf(">  mtu %s\n", detail(name, "mtu"));
	if ((a = address(SIOCGIFADDR, name))) {
		printf("        inet %s", a);
		if ((a = address(SIOCGIFNETMASK, name)))
			printf("  netmask %s", a);
		if ((on & IFF_BROADCAST) && (a = address(SIOCGIFBRDADDR, name)))
			printf("  broadcast %s", a);
		putchar('\n');
	}
	six(name);
	if (!(on & IFF_LOOPBACK))
		printf("        ether %s\n", detail(name, "address"));
	traffic(name, "rx", "RX");
	traffic(name, "tx", "TX");
	putchar('\n');
	return 0;
}

static int order(const void *a, const void *b)
{
	return atoi(detail(*(char *const *)a, "ifindex")) - atoi(detail(*(char *const *)b, "ifindex"));
}

static int show_all(int all)
{
	DIR *d = opendir("/sys/class/net");
	struct dirent *e;
	char *names[256];
	int n = 0, status = 0;
	if (!d) {
		perror("ifconfig: /sys/class/net");
		return 1;
	}
	while (n < 256 && (e = readdir(d)))
		if (*e->d_name != '.' && (names[n] = strdup(e->d_name)))
			n++;
	closedir(d);
	qsort(names, n, sizeof *names, order);
	for (int i = 0; i < n; i++)
		status |= show(names[i], all);
	return status;
}

static void set_address(unsigned long op, const char *name, uint32_t a, const char *what)
{
	struct ifreq r = { 0 };
	struct sockaddr_in *s = (struct sockaddr_in *)&r.ifr_addr;
	s->sin_family = AF_INET;
	s->sin_addr.s_addr = a;
	change(op, name, &r, what);
}

static void set_flag(const char *name, int bit, int on)
{
	struct ifreq r = { 0 };
	change(SIOCGIFFLAGS, name, &r, "flags");
	r.ifr_flags = on ? r.ifr_flags | bit : r.ifr_flags & ~bit;
	change(SIOCSIFFLAGS, name, &r, "flags");
}

static uint32_t parse(const char *s)
{
	struct in_addr a;
	if (inet_pton(AF_INET, s, &a) != 1) {
		fprintf(stderr, "ifconfig: invalid address: %s\n", s);
		exit(1);
	}
	return a.s_addr;
}

int main(int argc, char **argv)
{
	const char *name;
	char *slash, *end;
	uint32_t addr = 0, mask = 0, wide = 0;
	int has_addr = 0, has_mask = 0, has_wide = 0, up = -1, promisc = -1;
	long mtu = 0;
	if ((fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0) {
		perror("ifconfig: socket");
		return 1;
	}
	if (argc == 1 || (argc == 2 && !strcmp(argv[1], "-a")))
		return show_all(argc == 2);
	name = argv[1];
	if (*name == '-' || strlen(name) >= IFNAMSIZ)
		goto usage;
	if (argc == 2)
		return show(name, 1);
	for (int i = 2; i < argc; i++) {
		char *key = argv[i], *value = argv[i + 1];
		if (!strcmp(key, "up") || !strcmp(key, "down")) {
			up = *key == 'u';
		} else if (!strcmp(key, "promisc") || !strcmp(key, "-promisc")) {
			promisc = *key == 'p';
		} else if (!strcmp(key, "netmask") && value) {
			mask = parse(value);
			has_mask = 1;
			i++;
		} else if (!strcmp(key, "broadcast") && value) {
			wide = parse(value);
			has_wide = 1;
			i++;
		} else if (!strcmp(key, "mtu") && value) {
			mtu = strtol(value, &end, 10);
			if (*end || mtu < 1 || mtu > 65536)
				goto usage;
			i++;
		} else if (i == 2) {
			if ((slash = strchr(key, '/'))) {
				long n = strtol(slash + 1, &end, 10);
				if (!isdigit((unsigned char)slash[1]) || *end || n > 32)
					goto usage;
				*slash = 0;
				mask = n ? htonl(0xffffffffu << (32 - n)) : 0;
				has_mask = 1;
			}
			addr = parse(key);
			has_addr = 1;
		} else {
			goto usage;
		}
	}
	if (mtu) {
		struct ifreq r = { 0 };
		r.ifr_mtu = mtu;
		change(SIOCSIFMTU, name, &r, "mtu");
	}
	if (has_addr) {
		set_address(SIOCSIFADDR, name, addr, "address");
		if (up < 0)
			up = 1;
	}
	if (has_mask) {
		set_address(SIOCSIFNETMASK, name, mask, "netmask");
		if (has_addr && !has_wide && ntohl(~mask) > 1) {
			wide = addr | ~mask;
			has_wide = 1;
		}
	}
	if (has_wide)
		set_address(SIOCSIFBRDADDR, name, wide, "broadcast");
	if (promisc >= 0)
		set_flag(name, IFF_PROMISC, promisc);
	if (up >= 0)
		set_flag(name, IFF_UP, up);
	return 0;
usage:
	fprintf(stderr, "usage: ifconfig [-a] [IFACE]\n"
		"       ifconfig IFACE [ADDRESS[/LEN]] [netmask MASK] [broadcast ADDRESS] [mtu N] [[-]promisc] [up|down]\n");
	return 1;
}
