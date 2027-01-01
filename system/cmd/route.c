#include <arpa/inet.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
	fprintf(stderr, "usage: route [-n]\n"
		"       route add|del [-net|-host] default|ADDRESS[/LEN] [netmask MASK] [gw GATEWAY] [metric N] [[dev] IFACE]\n");
	exit(1);
}

static int show(void)
{
	FILE *f = fopen("/proc/net/route", "r");
	char line[256];
	if (!f) {
		perror("route: /proc/net/route");
		return 1;
	}
	fgets(line, sizeof line, f);
	printf("%-15s %-15s %-15s %-5s %-6s %s\n", "Destination", "Gateway", "Genmask", "Flags", "Metric", "Iface");
	while (fgets(line, sizeof line, f)) {
		char *v[8], *save, text[3][INET_ADDRSTRLEN], mark[4] = "", *m = mark;
		static const int column[] = { 1, 2, 7 };
		unsigned long flags;
		int n = 0;
		for (char *p = strtok_r(line, " \t\n", &save); p && n < 8; p = strtok_r(NULL, " \t\n", &save))
			v[n++] = p;
		if (n < 8 || !((flags = strtoul(v[3], NULL, 16)) & RTF_UP))
			continue;
		for (int i = 0; i < 3; i++) {
			struct in_addr a = { strtoul(v[column[i]], NULL, 16) };
			inet_ntop(AF_INET, &a, text[i], sizeof text[i]);
		}
		*m++ = 'U';
		if (flags & RTF_GATEWAY)
			*m++ = 'G';
		if (flags & RTF_HOST)
			*m++ = 'H';
		*m = 0;
		printf("%-15s %-15s %-15s %-5s %-6s %s\n", text[0], text[1], text[2], mark, v[6], v[0]);
	}
	fclose(f);
	return 0;
}

static int length(const char *mask)
{
	struct in_addr a;
	uint32_t m;
	int n = 0;
	if (inet_pton(AF_INET, mask, &a) != 1)
		usage();
	for (m = ntohl(a.s_addr); m & 0x80000000; m <<= 1)
		n++;
	if (m) {
		fprintf(stderr, "route: invalid netmask: %s\n", mask);
		exit(1);
	}
	return n;
}

int main(int argc, char **argv)
{
	char *args[12] = { "ip", "route" }, target[64];
	const char *to, *mask = NULL;
	int n = 4, i = 1;
	while (i < argc && !strcmp(argv[i], "-n"))
		i++;
	if (i == argc)
		return show();
	if (strcmp(argv[i], "add") && strcmp(argv[i], "del"))
		usage();
	args[2] = argv[i++];
	args[3] = target;
	if (i < argc && (!strcmp(argv[i], "-net") || !strcmp(argv[i], "-host")))
		i++;
	if (i == argc)
		usage();
	to = argv[i++];
	for (; i < argc; i++) {
		char *key = argv[i], *value = argv[i + 1];
		if (!strcmp(key, "netmask") && value) {
			mask = value;
			i++;
			continue;
		}
		if (n > 8)
			usage();
		if ((!strcmp(key, "gw") || !strcmp(key, "metric") || !strcmp(key, "dev")) && value) {
			args[n++] = !strcmp(key, "gw") ? "via" : key;
			args[n++] = value;
			i++;
		} else if (i == argc - 1) {
			args[n++] = "dev";
			args[n++] = key;
		} else {
			usage();
		}
	}
	if (mask && !strchr(to, '/') && strcmp(to, "default"))
		snprintf(target, sizeof target, "%s/%d", to, length(mask));
	else
		snprintf(target, sizeof target, "%s", !strcmp(to, "0.0.0.0") ? "default" : to);
	execvp("ip", args);
	perror("route: ip");
	return 1;
}
