#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static struct in_addr resolve(const char *name)
{
	struct addrinfo hints = { 0 }, *list;
	struct in_addr a;
	int e;
	hints.ai_family = AF_INET;
	if ((e = getaddrinfo(name, NULL, &hints, &list))) {
		fprintf(stderr, "arp: %s: %s\n", name, gai_strerror(e));
		exit(1);
	}
	a = ((struct sockaddr_in *)list->ai_addr)->sin_addr;
	freeaddrinfo(list);
	return a;
}

static int show(const char *host, const char *dev)
{
	FILE *f = fopen("/proc/net/arp", "r");
	char line[256], want[INET_ADDRSTRLEN] = "";
	int shown = 0;
	if (!f) {
		perror("arp: /proc/net/arp");
		return 1;
	}
	if (host) {
		struct in_addr a = resolve(host);
		inet_ntop(AF_INET, &a, want, sizeof want);
	}
	fgets(line, sizeof line, f);
	while (fgets(line, sizeof line, f)) {
		char *v[6], *save;
		unsigned long flags;
		int n = 0;
		for (char *p = strtok_r(line, " \n", &save); p && n < 6; p = strtok_r(NULL, " \n", &save))
			v[n++] = p;
		if (n < 6 || (dev && strcmp(dev, v[5])) || (host && strcmp(want, v[0])))
			continue;
		flags = strtoul(v[2], NULL, 16);
		if (!shown++)
			printf("%-16s %-18s %-5s %s\n", "Address", "HWaddress", "Flags", "Iface");
		printf("%-16s %-18s %-5s %s\n", v[0], flags & ATF_COM ? v[3] : "(incomplete)",
			flags & ATF_PERM ? "CM" : flags & ATF_COM ? "C" : "", v[5]);
	}
	fclose(f);
	if (host && !shown) {
		printf("%s (%s) -- no entry\n", host, want);
		return 1;
	}
	return 0;
}

static int hardware(const char *s, unsigned char *out)
{
	for (int i = 0; i < 6; i++) {
		char *end;
		unsigned long n = strtoul(s, &end, 16);
		if (end == s || end - s > 2 || *end != (i < 5 ? ':' : 0))
			return -1;
		out[i] = n;
		s = end + 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct arpreq r = { 0 };
	const char *dev = NULL;
	int c, drop = 0, set = 0, fd;
	while ((c = getopt(argc, argv, "adi:ns")) != -1)
		switch (c) {
		case 'a': case 'n': break;
		case 'd': drop = 1; break;
		case 'i': dev = optarg; break;
		case 's': set = 1; break;
		default: goto usage;
		}
	if ((drop && set) || argc - optind > 1 + set || ((drop || set) && argc - optind != 1 + set))
		goto usage;
	if (dev && strlen(dev) >= IFNAMSIZ)
		goto usage;
	if (!drop && !set)
		return show(argv[optind], dev);
	r.arp_pa.sa_family = AF_INET;
	((struct sockaddr_in *)&r.arp_pa)->sin_addr = resolve(argv[optind]);
	r.arp_ha.sa_family = 1;
	r.arp_flags = ATF_PERM | ATF_COM;
	if (dev)
		strcpy(r.arp_dev, dev);
	if (set && hardware(argv[optind + 1], (unsigned char *)r.arp_ha.sa_data)) {
		fprintf(stderr, "arp: invalid hardware address: %s\n", argv[optind + 1]);
		return 1;
	}
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || ioctl(fd, set ? SIOCSARP : SIOCDARP, &r)) {
		fprintf(stderr, "arp: %s: %s\n", argv[optind], strerror(errno));
		return 1;
	}
	return 0;
usage:
	fprintf(stderr, "usage: arp [-an] [-i IFACE] [HOST]\n       arp [-i IFACE] -d HOST\n       arp [-i IFACE] -s HOST ADDRESS\n");
	return 1;
}
