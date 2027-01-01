#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct owner {
	unsigned long inode;
	int pid, fd;
	char name[17];
};

struct row {
	const char *kind, *state;
	unsigned long recv, send, inode;
	char *local, *peer;
};

static struct owner *owners;
static struct row *rows;
static size_t nowners, nrows, rcap, ocap;
static int all, listening, people;

static void *need(void *p)
{
	if (!p) {
		fprintf(stderr, "ss: out of memory\n");
		exit(1);
	}
	return p;
}

static void find_owners(void)
{
	DIR *proc = opendir("/proc"), *d;
	struct dirent *e, *f;
	while (proc && (e = readdir(proc))) {
		char path[300], name[17] = "", link[64];
		FILE *c;
		if (!isdigit((unsigned char)*e->d_name))
			continue;
		snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
		if ((c = fopen(path, "r"))) {
			if (fgets(name, sizeof name, c))
				name[strcspn(name, "\n")] = 0;
			fclose(c);
		}
		snprintf(path, sizeof path, "/proc/%s/fd", e->d_name);
		if (!(d = opendir(path)))
			continue;
		while ((f = readdir(d))) {
			ssize_t n;
			snprintf(path, sizeof path, "/proc/%s/fd/%s", e->d_name, f->d_name);
			n = readlink(path, link, sizeof link - 1);
			if (n < 9)
				continue;
			link[n] = 0;
			if (strncmp(link, "socket:[", 8))
				continue;
			if (nowners == ocap)
				owners = need(realloc(owners, (ocap = ocap * 2 + 64) * sizeof *owners));
			owners[nowners].inode = strtoul(link + 8, NULL, 10);
			owners[nowners].pid = atoi(e->d_name);
			owners[nowners].fd = atoi(f->d_name);
			strcpy(owners[nowners++].name, name);
		}
		closedir(d);
	}
	if (proc)
		closedir(proc);
}

static void add(const char *kind, const char *state, int passive, unsigned long recv, unsigned long send,
		unsigned long inode, const char *local, const char *peer)
{
	struct row *r;
	if (!all && passive != listening)
		return;
	if (nrows == rcap)
		rows = need(realloc(rows, (rcap = rcap * 2 + 64) * sizeof *rows));
	r = &rows[nrows++];
	r->kind = kind;
	r->state = state;
	r->recv = recv;
	r->send = send;
	r->inode = inode;
	r->local = need(strdup(local));
	r->peer = need(strdup(peer));
}

static void endpoint(char *s, int v6, char *out, size_t size)
{
	char addr[INET6_ADDRSTRLEN] = "?", *port = strchr(s, ':');
	unsigned word[4] = { 0 };
	unsigned long n = port ? strtoul(port + 1, NULL, 16) : 0;
	for (int i = 0; i < (v6 ? 4 : 1); i++) {
		char hex[9] = "";
		if (strlen(s) < (size_t)i * 8 + 8)
			break;
		memcpy(hex, s + i * 8, 8);
		word[i] = strtoul(hex, NULL, 16);
	}
	inet_ntop(v6 ? AF_INET6 : AF_INET, word, addr, sizeof addr);
	if (n)
		snprintf(out, size, v6 ? "[%s]:%lu" : "%s:%lu", addr, n);
	else
		snprintf(out, size, v6 ? "[%s]:*" : "%s:*", addr);
}

static void internet(const char *path, const char *kind, int v6)
{
	static const char *const states[] = { "?", "ESTAB", "SYN-SENT", "SYN-RECV", "FIN-WAIT-1", "FIN-WAIT-2",
		"TIME-WAIT", "UNCONN", "CLOSE-WAIT", "LAST-ACK", "LISTEN", "CLOSING", "SYN-RECV" };
	FILE *f = fopen(path, "r");
	char *line = NULL, local[64], peer[64];
	size_t cap = 0;
	if (!f)
		return;
	getline(&line, &cap, f);
	while (getline(&line, &cap, f) > 0) {
		char *v[10], *save, *colon;
		unsigned long state;
		int n = 0;
		for (char *p = strtok_r(line, " \n", &save); p && n < 10; p = strtok_r(NULL, " \n", &save))
			v[n++] = p;
		if (n < 10)
			continue;
		state = strtoul(v[3], NULL, 16);
		endpoint(v[1], v6, local, sizeof local);
		endpoint(v[2], v6, peer, sizeof peer);
		colon = strchr(v[4], ':');
		add(kind, states[state < 13 ? state : 0], state == 10 || state == 7, colon ? strtoul(colon + 1, NULL, 16) : 0,
			strtoul(v[4], NULL, 16), strtoul(v[9], NULL, 10), local, peer);
	}
	free(line);
	fclose(f);
}

static void local_sockets(void)
{
	FILE *f = fopen("/proc/net/unix", "r");
	char *line = NULL;
	size_t cap = 0;
	if (!f)
		return;
	getline(&line, &cap, f);
	while (getline(&line, &cap, f) > 0) {
		char *v[7], *p = line, name[200];
		unsigned long flags, type, state;
		int n = 0;
		line[strcspn(line, "\n")] = 0;
		while (n < 7 && *p) {
			while (*p == ' ')
				p++;
			v[n++] = p;
			p += strcspn(p, " ");
			if (*p)
				*p++ = 0;
		}
		if (n < 7)
			continue;
		flags = strtoul(v[3], NULL, 16);
		type = strtoul(v[4], NULL, 16);
		state = strtoul(v[5], NULL, 16);
		snprintf(name, sizeof name, "%s", *p ? p : "*");
		for (char *q = name; *q; q++)
			if ((unsigned char)*q < ' ' || *q == 127)
				*q = '?';
		add(type == 1 ? "u_str" : type == 2 ? "u_dgr" : "u_seq",
			flags & 0x10000 ? "LISTEN" : state == 3 ? "ESTAB" : "UNCONN", state != 3, 0, 0,
			strtoul(v[6], NULL, 10), name, "*");
	}
	free(line);
	fclose(f);
}

static void print(int kinds, int header)
{
	int local = 19, peer = 17;
	for (size_t i = 0; i < nrows; i++) {
		int a = strlen(rows[i].local), b = strlen(rows[i].peer);
		local = a > local ? a : local;
		peer = b > peer ? b : peer;
	}
	if (header) {
		if (kinds)
			printf("%-5s ", "Netid");
		printf("%-10s %6s %6s %-*s %-*s%s\n", "State", "Recv-Q", "Send-Q", local, "Local Address:Port",
			people ? peer : 0, "Peer Address:Port", people ? " Process" : "");
	}
	for (size_t i = 0; i < nrows; i++) {
		struct row *r = &rows[i];
		int some = 0;
		if (kinds)
			printf("%-5s ", r->kind);
		printf("%-10s %6lu %6lu %-*s %-*s", r->state, r->recv, r->send, local, r->local, people ? peer : 0, r->peer);
		for (size_t k = 0; people && r->inode && k < nowners; k++)
			if (owners[k].inode == r->inode) {
				printf("%s(\"%s\",pid=%d,fd=%d)", some ? "," : " users:(", owners[k].name, owners[k].pid, owners[k].fd);
				some = 1;
			}
		puts(some ? ")" : "");
	}
}

int main(int argc, char **argv)
{
	int c, tcp = 0, udp = 0, unix_too = 0, v4 = 0, v6 = 0, header = 1;
	while ((c = getopt(argc, argv, "46Halnptux")) != -1)
		switch (c) {
		case '4': v4 = 1; break;
		case '6': v6 = 1; break;
		case 'H': header = 0; break;
		case 'a': all = 1; break;
		case 'l': listening = 1; break;
		case 'n': break;
		case 'p': people = 1; break;
		case 't': tcp = 1; break;
		case 'u': udp = 1; break;
		case 'x': unix_too = 1; break;
		default: goto usage;
		}
	if (optind < argc)
		goto usage;
	if (!tcp && !udp && !unix_too)
		tcp = udp = 1, unix_too = !v4 && !v6;
	if (!v4 && !v6)
		v4 = v6 = 1;
	if (people)
		find_owners();
	if (unix_too)
		local_sockets();
	if (udp && v4)
		internet("/proc/net/udp", "udp", 0);
	if (udp && v6)
		internet("/proc/net/udp6", "udp", 1);
	if (tcp && v4)
		internet("/proc/net/tcp", "tcp", 0);
	if (tcp && v6)
		internet("/proc/net/tcp6", "tcp", 1);
	print(tcp + udp + unix_too > 1, header);
	return 0;
usage:
	fprintf(stderr, "usage: ss [-46Halnptux]\n");
	return 1;
}
