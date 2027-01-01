#include <account.h>
#include <aead.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <hash.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netpacket.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CONF "/etc/wifi.conf"
#define STATUS "/run/wifi.status"
#define PIDFILE "/run/wifi.pid"

#define AF_NETLINK 16
#define NETLINK_GENERIC 16
#define SOL_NETLINK 270
#define NETLINK_ADD_MEMBERSHIP 1
#define NLM_F_REQUEST 1
#define NLM_F_ACK 4
#define NLM_F_DUMP 0x300
#define NLMSG_ERROR 2
#define NLMSG_DONE 3
#define NLA_F_NESTED 0x8000
#define GENL_ID_CTRL 16
#define CTRL_CMD_GETFAMILY 3
#define CTRL_ATTR_FAMILY_ID 1
#define CTRL_ATTR_FAMILY_NAME 2
#define CTRL_ATTR_MCAST_GROUPS 7

#define CMD_NEW_KEY 11
#define CMD_SET_STATION 18
#define CMD_GET_SCAN 32
#define CMD_TRIGGER_SCAN 33
#define CMD_NEW_SCAN_RESULTS 34
#define CMD_SCAN_ABORTED 35
#define CMD_CONNECT 46
#define CMD_DISCONNECT 48

#define A_IFINDEX 3
#define A_MAC 6
#define A_KEY_DATA 7
#define A_KEY_IDX 8
#define A_KEY_CIPHER 9
#define A_KEY_SEQ 10
#define A_WIPHY_FREQ 38
#define A_IE 42
#define A_SCAN_SSIDS 45
#define A_BSS 47
#define A_SSID 52
#define A_AUTH_TYPE 53
#define A_REASON_CODE 54
#define A_KEY_TYPE 55
#define A_STA_FLAGS2 67
#define A_CONTROL_PORT 68
#define A_PRIVACY 70
#define A_STATUS_CODE 72
#define A_PAIRWISE 73
#define A_GROUP 74
#define A_WPA_VERSIONS 75
#define A_AKM 76

#define BSS_BSSID 1
#define BSS_FREQUENCY 2
#define BSS_CAPABILITY 5
#define BSS_IES 6
#define BSS_SIGNAL 7
#define BSS_BEACON_IES 11

#define CCMP 0x000fac04
#define TKIP 0x000fac02
#define PSK 0x000fac02

enum { OPEN, WPA2, NOPE };

struct bss {
	unsigned char bssid[6], ssid[32];
	int ssid_len, freq, signal, sec;
	uint32_t group;
	const char *why;
	unsigned char rsn[257];
	int rsn_len;
};

struct net {
	char ssid[33];
	int open;
	unsigned char psk[32];
};

static int nl, ev, family, ifindex;
static unsigned seq;
static char ifname[IFNAMSIZ];
static unsigned char own[6];
static struct bss found[128];
static int nfound;
static volatile sig_atomic_t reload, stop;
static pid_t dhcp_pid;

static int hexbyte(const char *p)
{
	int v = 0, i;
	for (i = 0; i < 2; i++) {
		int c = p[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= c - '0';
		else if ((c | 32) >= 'a' && (c | 32) <= 'f')
			v |= (c | 32) - 'a' + 10;
		else
			return -1;
	}
	return v;
}

static void nap(long ms)
{
	struct timespec t = { ms / 1000, ms % 1000 * 1000000 };
	nanosleep(&t, NULL);
}

static void die(const char *fmt, const char *a)
{
	fprintf(stderr, "wifi: ");
	fprintf(stderr, fmt, a);
	fprintf(stderr, "\n");
	exit(1);
}

struct msg {
	unsigned char b[1024];
	size_t n;
};

static void put(struct msg *m, int type, const void *p, size_t len)
{
	unsigned char *a = m->b + m->n;
	if (m->n + 4 + len + 3 > sizeof m->b)
		die("%s", "message too long");
	a[0] = 4 + len;
	a[1] = (4 + len) >> 8;
	a[2] = type;
	a[3] = type >> 8;
	memcpy(a + 4, p, len);
	memset(a + 4 + len, 0, (4 - len % 4) % 4);
	m->n += (4 + len + 3) & ~3u;
}

static void put32(struct msg *m, int type, uint32_t v)
{
	put(m, type, &v, 4);
}

static size_t nest(struct msg *m, int type)
{
	put(m, type | NLA_F_NESTED, "", 0);
	return m->n - 4;
}

static void end(struct msg *m, size_t at)
{
	size_t len = m->n - at;
	m->b[at] = len;
	m->b[at + 1] = len >> 8;
}

static void start(struct msg *m, int fam, int cmd, int flags)
{
	memset(m->b, 0, 20);
	m->n = 20;
	m->b[4] = fam;
	m->b[5] = fam >> 8;
	flags |= NLM_F_REQUEST | NLM_F_ACK;
	m->b[6] = flags;
	m->b[7] = flags >> 8;
	seq++;
	memcpy(m->b + 8, &seq, 4);
	m->b[16] = cmd;
	m->b[17] = 1;
}

static void attrs(const unsigned char *p, size_t len, const unsigned char **tb, size_t *tl, int max)
{
	memset(tb, 0, sizeof *tb * (max + 1));
	while (len >= 4) {
		size_t l = p[0] | p[1] << 8;
		int type = (p[2] | p[3] << 8) & 0x3fff;
		if (l < 4 || l > len)
			break;
		if (type <= max) {
			tb[type] = p + 4;
			tl[type] = l - 4;
		}
		l = (l + 3) & ~3u;
		if (l >= len)
			break;
		p += l;
		len -= l;
	}
}

static uint32_t get32(const unsigned char *p)
{
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

typedef void (*reply_fn)(const unsigned char *, size_t, void *);

static int call(struct msg *m, reply_fn fn, void *arg)
{
	static unsigned char buf[65536];
	uint32_t len = m->n;
	memcpy(m->b, &len, 4);
	if (send(nl, m->b, m->n, 0) < 0)
		return -errno;
	for (;;) {
		struct pollfd w = { nl, POLLIN, 0 };
		unsigned char *p = buf;
		ssize_t n;
		int r = poll(&w, 1, 5000);
		if (r == 0)
			return -ETIMEDOUT;
		if (r < 0) {
			if (errno == EINTR && !stop)
				continue;
			return -errno;
		}
		if ((n = recv(nl, buf, sizeof buf, 0)) < 0) {
			if (errno == EINTR && !stop)
				continue;
			return -errno;
		}
		while (n >= 16) {
			uint32_t l = get32(p), s = get32(p + 8);
			int type = p[4] | p[5] << 8;
			if (l < 16 || l > (uint32_t)n)
				break;
			if (s == seq) {
				if (type == NLMSG_ERROR)
					return l >= 20 ? (int)get32(p + 16) : -EIO;
				if (type == NLMSG_DONE)
					return 0;
				if (fn && l >= 20)
					fn(p + 20, l - 20, arg);
			}
			l = (l + 3) & ~3u;
			p += l;
			n -= l;
		}
	}
}

struct groups {
	int scan, mlme;
};

static void family_reply(const unsigned char *p, size_t n, void *arg)
{
	const unsigned char *tb[8], *g;
	size_t tl[8], gl;
	struct groups *gr = arg;
	attrs(p, n, tb, tl, 7);
	if (tb[CTRL_ATTR_FAMILY_ID])
		family = tb[CTRL_ATTR_FAMILY_ID][0] | tb[CTRL_ATTR_FAMILY_ID][1] << 8;
	if (!tb[CTRL_ATTR_MCAST_GROUPS])
		return;
	g = tb[CTRL_ATTR_MCAST_GROUPS];
	gl = tl[CTRL_ATTR_MCAST_GROUPS];
	while (gl >= 4) {
		size_t l = g[0] | g[1] << 8;
		const unsigned char *t[3];
		size_t tt[3];
		if (l < 4 || l > gl)
			break;
		attrs(g + 4, l - 4, t, tt, 2);
		if (t[1] && t[2]) {
			if (!strcmp((const char *)t[1], "scan"))
				gr->scan = get32(t[2]);
			if (!strcmp((const char *)t[1], "mlme"))
				gr->mlme = get32(t[2]);
		}
		l = (l + 3) & ~3u;
		if (l >= gl)
			break;
		g += l;
		gl -= l;
	}
}

static int has_wireless(void)
{
	DIR *d = opendir("/sys/class/net");
	struct dirent *e;
	char path[300];
	int yes = 0;
	while (d && !yes && (e = readdir(d))) {
		snprintf(path, sizeof path, "/sys/class/net/%s/wireless", e->d_name);
		yes = e->d_name[0] != '.' && access(path, F_OK) == 0;
	}
	if (d)
		closedir(d);
	return yes;
}

static void find_iface(const char *want)
{
	DIR *d;
	struct dirent *e;
	char path[300];
	if (want)
		snprintf(ifname, sizeof ifname, "%s", want);
	else if ((d = opendir("/sys/class/net"))) {
		while ((e = readdir(d)))
			if (e->d_name[0] != '.') {
				snprintf(path, sizeof path, "/sys/class/net/%s/wireless", e->d_name);
				if (!access(path, F_OK) && (!*ifname || strcmp(e->d_name, ifname) < 0))
					snprintf(ifname, sizeof ifname, "%s", e->d_name);
			}
		closedir(d);
	}
	if (!*ifname || !(ifindex = if_nametoindex(ifname)))
		die("%s", "no Wi-Fi card found: no driver for it, or its firmware is missing (see dmesg)");
	snprintf(path, sizeof path, "/sys/class/net/%s/address", ifname);
	{
		char a[32] = "";
		int fd = open(path, O_RDONLY), i, v;
		if (fd < 0 || read(fd, a, sizeof a - 1) < 17)
			die("%s", "cannot read the address of the card");
		close(fd);
		for (i = 0; i < 6; i++) {
			if ((v = hexbyte(a + 3 * i)) < 0)
				die("%s", "cannot read the address of the card");
			own[i] = v;
		}
	}
}

static void unblock(void)
{
	DIR *d = opendir("/sys/class/rfkill");
	struct dirent *e;
	char path[300], type[16];
	if (!d)
		return;
	while ((e = readdir(d))) {
		int fd;
		ssize_t n;
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "/sys/class/rfkill/%s/type", e->d_name);
		if ((fd = open(path, O_RDONLY)) < 0)
			continue;
		n = read(fd, type, sizeof type - 1);
		close(fd);
		if (n < 4 || strncmp(type, "wlan", 4))
			continue;
		snprintf(path, sizeof path, "/sys/class/rfkill/%s/soft", e->d_name);
		if ((fd = open(path, O_WRONLY)) >= 0) {
			n = write(fd, "0", 1);
			close(fd);
		}
	}
	closedir(d);
}

static void open_nl(const char *want)
{
	struct msg m;
	struct groups g = { -1, -1 };
	struct ifreq r;
	int s;
	find_iface(want);
	unblock();
	if ((nl = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC)) < 0 ||
	    (ev = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC)) < 0)
		die("netlink: %s", strerror(errno));
	start(&m, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0);
	put(&m, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
	if (call(&m, family_reply, &g) < 0 || !family || g.scan < 0 || g.mlme < 0)
		die("%s", "the kernel has no Wi-Fi support");
	{
		uint32_t sa[3] = { AF_NETLINK, 0, 0 };
		if (bind(ev, (struct sockaddr *)sa, sizeof sa) < 0)
			die("netlink: %s", strerror(errno));
	}
	if (setsockopt(ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &g.scan, 4) < 0 ||
	    setsockopt(ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &g.mlme, 4) < 0)
		die("netlink: %s", strerror(errno));
	memset(&r, 0, sizeof r);
	snprintf(r.ifr_name, sizeof r.ifr_name, "%s", ifname);
	s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s < 0 || ioctl(s, SIOCGIFFLAGS, &r) < 0)
		die("%s", strerror(errno));
	if (!(r.ifr_flags & IFF_UP)) {
		r.ifr_flags |= IFF_UP;
		if (ioctl(s, SIOCSIFFLAGS, &r) < 0)
			die("cannot turn the card on: %s", errno == 132 ? "it is switched off (key or switch)" : strerror(errno));
	}
	close(s);
}

static int event(int timeout_ms, const unsigned char **tb, size_t *tl)
{
	static unsigned char buf[16384];
	struct pollfd p = { ev, POLLIN, 0 };
	ssize_t n;
	if (poll(&p, 1, timeout_ms) <= 0)
		return -1;
	n = recv(ev, buf, sizeof buf, 0);
	if (n < 20)
		return 0;
	attrs(buf + 20, n - 20, tb, tl, 80);
	if (!tb[A_IFINDEX] || (int)get32(tb[A_IFINDEX]) != ifindex)
		return 0;
	return buf[16];
}

static void parse_rsn(struct bss *b, const unsigned char *ie, int len)
{
	int i, n, psk = 0, sae = 0, ccmp = 0;
	const unsigned char *p = ie + 2, *e = ie + len;
	memcpy(b->rsn, ie, len);
	b->rsn_len = len;
	if (len < 8)
		goto bad;
	b->group = (uint32_t)p[2] << 24 | p[3] << 16 | p[4] << 8 | p[5];
	p += 6;
	if (e - p < 2)
		goto bad;
	n = p[0] | p[1] << 8;
	for (p += 2, i = 0; i < n && e - p >= 4; i++, p += 4)
		ccmp |= !memcmp(p, "\x00\x0f\xac\x04", 4);
	if (e - p < 2)
		goto bad;
	n = p[0] | p[1] << 8;
	for (p += 2, i = 0; i < n && e - p >= 4; i++, p += 4) {
		psk |= !memcmp(p, "\x00\x0f\xac\x02", 4);
		sae |= !memcmp(p, "\x00\x0f\xac\x08", 4);
	}
	if (e - p >= 2 && (p[0] & 0x40)) {
		b->why = "needs protected management frames (WPA3), not supported yet";
		return;
	}
	if (!ccmp)
		b->why = "old encryption (TKIP only), not supported";
	else if (b->group != CCMP && b->group != TKIP)
		b->why = "unusual group encryption, not supported";
	else if (psk)
		b->sec = WPA2;
	else
		b->why = sae ? "WPA3 only, not supported yet" : "enterprise network, not supported";
	if (b->sec == WPA2)
		b->why = NULL;
	return;
bad:
	b->why = "damaged security information";
}

static void scan_reply(const unsigned char *p, size_t n, void *arg)
{
	const unsigned char *tb[81], *bt[12], *ie;
	size_t tl[81], bl[12];
	struct bss *b;
	int len, privacy, rsn = 0;
	(void)arg;
	attrs(p, n, tb, tl, 80);
	if (!tb[A_BSS] || nfound == (int)(sizeof found / sizeof *found))
		return;
	attrs(tb[A_BSS], tl[A_BSS], bt, bl, 11);
	ie = bt[BSS_IES] ? bt[BSS_IES] : bt[BSS_BEACON_IES];
	len = bt[BSS_IES] ? bl[BSS_IES] : bl[BSS_BEACON_IES];
	if (!bt[BSS_BSSID] || !ie)
		return;
	b = &found[nfound];
	memset(b, 0, sizeof *b);
	memcpy(b->bssid, bt[BSS_BSSID], 6);
	b->freq = bt[BSS_FREQUENCY] ? (int)get32(bt[BSS_FREQUENCY]) : 0;
	b->signal = bt[BSS_SIGNAL] ? (int32_t)get32(bt[BSS_SIGNAL]) / 100 : -100;
	privacy = bt[BSS_CAPABILITY] && (bt[BSS_CAPABILITY][0] & 0x10);
	b->sec = privacy ? NOPE : OPEN;
	b->why = privacy ? "WEP or WPA1, too old to be safe" : NULL;
	b->ssid_len = -1;
	while (len >= 2 && ie[1] + 2 <= len) {
		if (ie[0] == 0 && ie[1] <= 32 && b->ssid_len < 0) {
			b->ssid_len = ie[1];
			memcpy(b->ssid, ie + 2, ie[1]);
		} else if (ie[0] == 48 && !rsn) {
			rsn = 1;
			parse_rsn(b, ie, ie[1] + 2);
		}
		len -= ie[1] + 2;
		ie += ie[1] + 2;
	}
	if (b->ssid_len <= 0 || !b->ssid[0])
		return;
	if (memchr(b->ssid, 0, b->ssid_len) || memchr(b->ssid, '\n', b->ssid_len))
		return;
	nfound++;
}

static int scan(const struct net *nets, int nnets)
{
	struct msg m;
	const unsigned char *tb[81];
	size_t tl[81], at;
	int r, i, tries;
	time_t until;
	for (tries = 0;; tries++) {
		start(&m, family, CMD_TRIGGER_SCAN, 0);
		put32(&m, A_IFINDEX, ifindex);
		at = nest(&m, A_SCAN_SSIDS);
		put(&m, 1, "", 0);
		for (i = 0; i < nnets && i < 3; i++)
			put(&m, 2 + i, nets[i].ssid, strlen(nets[i].ssid));
		end(&m, at);
		r = call(&m, NULL, NULL);
		if (r == -EBUSY && tries < 10) {
			sleep(1);
			continue;
		}
		if (r == -EINVAL && nnets) {
			nnets = 0;
			continue;
		}
		if (r < 0) {
			errno = -r;
			return -1;
		}
		break;
	}
	until = time(NULL) + 20;
	while (time(NULL) < until) {
		r = event(1000, tb, tl);
		if (r == CMD_SCAN_ABORTED) {
			errno = EAGAIN;
			return -1;
		}
		if (r == CMD_NEW_SCAN_RESULTS)
			break;
	}
	nfound = 0;
	start(&m, family, CMD_GET_SCAN, NLM_F_DUMP);
	put32(&m, A_IFINDEX, ifindex);
	r = call(&m, scan_reply, NULL);
	return r < 0 ? (errno = -r, -1) : nfound;
}

static int by_signal(const void *a, const void *b)
{
	return ((const struct bss *)b)->signal - ((const struct bss *)a)->signal;
}

static void show_ssid(const unsigned char *s, int n)
{
	int i;
	for (i = 0; i < n; i++)
		putchar(s[i] < 32 || s[i] == 127 ? '?' : s[i]);
}

static int read_conf(struct net *nets, int max)
{
	FILE *f = fopen(CONF, "r");
	char line[256];
	int n = 0;
	if (!f)
		return 0;
	while (n < max && fgets(line, sizeof line, f)) {
		char *nl = strchr(line, '\n');
		struct net *t = &nets[n];
		if (nl)
			*nl = 0;
		memset(t, 0, sizeof *t);
		if (!strncmp(line, "open ", 5) && strlen(line + 5) <= 32) {
			t->open = 1;
			strcpy(t->ssid, line + 5);
		} else if (!strncmp(line, "psk ", 4) && strlen(line) > 69 && line[68] == ' ' && strlen(line + 69) <= 32) {
			int i, ok = 1;
			for (i = 0; i < 32 && ok; i++) {
				int v = hexbyte(line + 4 + 2 * i);
				ok = v >= 0;
				t->psk[i] = v;
			}
			if (!ok)
				continue;
			strcpy(t->ssid, line + 69);
		} else
			continue;
		if (*t->ssid)
			n++;
	}
	fclose(f);
	return n;
}

static int write_conf(const struct net *nets, int n)
{
	FILE *f;
	int i, j;
	umask(077);
	if (!(f = fopen(CONF ".new", "w")))
		return -1;
	for (i = 0; i < n; i++) {
		if (nets[i].open) {
			fprintf(f, "open %s\n", nets[i].ssid);
			continue;
		}
		fprintf(f, "psk ");
		for (j = 0; j < 32; j++)
			fprintf(f, "%02x", nets[i].psk[j]);
		fprintf(f, " %s\n", nets[i].ssid);
	}
	if (fflush(f) || fsync(fileno(f)) < 0) {
		fclose(f);
		return -1;
	}
	if (fclose(f) || rename(CONF ".new", CONF) < 0)
		return -1;
	return 0;
}

static void status(const char *state, const char *ssid)
{
	FILE *f = fopen(STATUS ".new", "w");
	if (f) {
		fchmod(fileno(f), 0644);
		fprintf(f, "%s %s\n", state, ssid);
		if (!fclose(f))
			rename(STATUS ".new", STATUS);
	}
}

static void pbkdf2(const char *pass, const char *ssid, unsigned char out[32])
{
	unsigned char salt[36], u[20], t[20];
	size_t sl = strlen(ssid);
	int blk, i, j;
	for (blk = 1; blk <= 2; blk++) {
		memcpy(salt, ssid, sl);
		salt[sl] = 0;
		salt[sl + 1] = 0;
		salt[sl + 2] = 0;
		salt[sl + 3] = blk;
		hmac_once(HASH_SHA1, pass, strlen(pass), salt, sl + 4, u);
		memcpy(t, u, 20);
		for (i = 1; i < 4096; i++) {
			hmac_once(HASH_SHA1, pass, strlen(pass), u, 20, u);
			for (j = 0; j < 20; j++)
				t[j] ^= u[j];
		}
		memcpy(out + 20 * (blk - 1), t, blk == 1 ? 20 : 12);
	}
	wipe(u, sizeof u);
	wipe(t, sizeof t);
}

struct hs {
	const struct bss *ap;
	const unsigned char *pmk;
	unsigned char anonce[32], snonce[32], ptk[48], tptk[48], replay[8], reply[8], ie[22], gtk[32];
	int have_replay, eapol_ver, got1, installed, gtk_len;
};

static int new_key(const unsigned char *mac, int idx, uint32_t cipher, const unsigned char *key, int len, const unsigned char *rsc)
{
	struct msg m;
	unsigned char i = idx;
	start(&m, family, CMD_NEW_KEY, 0);
	put32(&m, A_IFINDEX, ifindex);
	put(&m, A_KEY_DATA, key, len);
	put(&m, A_KEY_IDX, &i, 1);
	put32(&m, A_KEY_CIPHER, cipher);
	put32(&m, A_KEY_TYPE, mac ? 1 : 0);
	if (mac)
		put(&m, A_MAC, mac, 6);
	if (rsc)
		put(&m, A_KEY_SEQ, rsc, 6);
	return call(&m, NULL, NULL);
}

static int authorize(const unsigned char *mac)
{
	struct msg m;
	uint32_t f[2] = { 2, 2 };
	start(&m, family, CMD_SET_STATION, 0);
	put32(&m, A_IFINDEX, ifindex);
	put(&m, A_MAC, mac, 6);
	put(&m, A_STA_FLAGS2, f, 8);
	return call(&m, NULL, NULL);
}

static int unwrap(const unsigned char *kek, const unsigned char *in, int len, unsigned char *out)
{
	unsigned char rk[240], a[8], b[16];
	int n = len / 8 - 1, i, j;
	if (len % 8 || n < 2)
		return -1;
	aes_expand(kek, 16, rk);
	memcpy(a, in, 8);
	memcpy(out, in + 8, 8 * n);
	for (j = 5; j >= 0; j--)
		for (i = n; i >= 1; i--) {
			uint64_t t = (uint64_t)n * j + i;
			int k;
			memcpy(b, a, 8);
			for (k = 0; k < 8; k++)
				b[7 - k] ^= t >> (8 * k);
			memcpy(b + 8, out + 8 * (i - 1), 8);
			aes_decrypt(rk, 10, b, 1);
			memcpy(a, b, 8);
			memcpy(out + 8 * (i - 1), b + 8, 8);
		}
	wipe(rk, sizeof rk);
	return memcmp(a, "\xa6\xa6\xa6\xa6\xa6\xa6\xa6\xa6", 8) ? -1 : n * 8;
}

static void prf(const unsigned char *pmk, const struct hs *h, unsigned char *out)
{
	unsigned char data[23 + 76 + 1], *d = data + 23, t[20];
	const unsigned char *aa = h->ap->bssid;
	int lo = memcmp(aa, own, 6) < 0, nlo = memcmp(h->anonce, h->snonce, 32) < 0, i;
	memcpy(data, "Pairwise key expansion", 23);
	memcpy(d, lo ? aa : own, 6);
	memcpy(d + 6, lo ? own : aa, 6);
	memcpy(d + 12, nlo ? h->anonce : h->snonce, 32);
	memcpy(d + 44, nlo ? h->snonce : h->anonce, 32);
	for (i = 0; i < 3; i++) {
		data[99] = i;
		hmac_once(HASH_SHA1, pmk, 32, data, sizeof data, t);
		memcpy(out + 20 * i, t, i < 2 ? 20 : 8);
	}
	wipe(t, sizeof t);
}

static void mic(const unsigned char *kck, unsigned char *f, size_t n)
{
	unsigned char t[20];
	memset(f + 81, 0, 16);
	hmac_once(HASH_SHA1, kck, 16, f, n, t);
	memcpy(f + 81, t, 16);
}

static int send_key(int pkt, struct hs *h, const unsigned char *kck, unsigned info, const unsigned char *nonce, const unsigned char *data, int dlen)
{
	unsigned char f[200];
	size_t n = 99 + dlen;
	struct sockaddr_ll to;
	memset(f, 0, n);
	f[0] = h->eapol_ver;
	f[1] = 3;
	f[2] = (n - 4) >> 8;
	f[3] = n - 4;
	f[4] = 2;
	f[5] = info >> 8;
	f[6] = info;
	memcpy(f + 9, h->reply, 8);
	if (nonce)
		memcpy(f + 17, nonce, 32);
	f[97] = dlen >> 8;
	f[98] = dlen;
	if (dlen)
		memcpy(f + 99, data, dlen);
	mic(kck, f, n);
	memset(&to, 0, sizeof to);
	to.sll_family = AF_PACKET;
	to.sll_protocol = htons(0x888e);
	to.sll_ifindex = ifindex;
	to.sll_halen = 6;
	memcpy(to.sll_addr, h->ap->bssid, 6);
	return sendto(pkt, f, n, 0, (struct sockaddr *)&to, sizeof to) < 0 ? -1 : 0;
}

static int install_gtk(struct hs *h, const unsigned char *kd, int len, const unsigned char *rsc)
{
	unsigned char key[32];
	int klen;
	while (len >= 2 && kd[1] + 2 <= len) {
		if (kd[0] == 0xdd && kd[1] >= 6 + 16 && !memcmp(kd + 2, "\x00\x0f\xac\x01", 4)) {
			klen = kd[1] - 6;
			if (klen > 32)
				return -1;
			memcpy(key, kd + 8, klen);
			if (h->ap->group == TKIP && klen == 32) {
				memcpy(key + 16, kd + 8 + 24, 8);
				memcpy(key + 24, kd + 8 + 16, 8);
			}
			if (h->gtk_len == klen && ct_equal(h->gtk, key, klen)) {
				wipe(key, sizeof key);
				return 0;
			}
			memcpy(h->gtk, key, klen);
			h->gtk_len = klen;
			klen = new_key(NULL, kd[6] & 3, h->ap->group, key, klen, rsc);
			wipe(key, sizeof key);
			return klen;
		}
		if (kd[0] == 0xdd && kd[1] == 0)
			break;
		len -= kd[1] + 2;
		kd += kd[1] + 2;
	}
	return -1;
}

static int rsn_in(const unsigned char *kd, int len, const struct bss *ap)
{
	while (len >= 2 && kd[1] + 2 <= len) {
		if (kd[0] == 48)
			return ap->rsn_len == kd[1] + 2 && !memcmp(kd, ap->rsn, ap->rsn_len);
		len -= kd[1] + 2;
		kd += kd[1] + 2;
	}
	return 0;
}

static int eapol(int pkt, struct hs *h)
{
	unsigned char f[2048], kd[1024], m[16], *key;
	struct sockaddr_ll from;
	socklen_t fl = sizeof from;
	ssize_t n = recvfrom(pkt, f, sizeof f, 0, (struct sockaddr *)&from, &fl);
	unsigned info;
	int dlen, klen = 0;
	if (n < 99 || f[1] != 3 || f[4] != 2 || memcmp(from.sll_addr, h->ap->bssid, 6))
		return 0;
	info = f[5] << 8 | f[6];
	dlen = f[97] << 8 | f[98];
	if (99 + dlen > n || dlen > (int)sizeof kd + 8 || (info & 7) != 2 || !(info & 0x80))
		return 0;
	if (h->have_replay && memcmp(f + 9, h->replay, 8) <= 0)
		return 0;
	if ((info & 8) && !(info & 0x100)) {
		if (h->installed)
			return 0;
		h->eapol_ver = f[0] == 1 || f[0] == 2 ? f[0] : 1;
		memcpy(h->anonce, f + 17, 32);
		memcpy(h->reply, f + 9, 8);
		if (getrandom(h->snonce, 32, 0) != 32)
			return -1;
		prf(h->pmk, h, h->tptk);
		h->got1 = 1;
		return send_key(pkt, h, h->tptk, 0x0108 | 2, h->snonce, h->ie, sizeof h->ie) < 0 ? -1 : 0;
	}
	if (!(info & 0x100) || !h->got1)
		return 0;
	key = (info & 8) && !h->installed ? h->tptk : h->ptk;
	memcpy(m, f + 81, 16);
	mic(key, f, 99 + dlen);
	if (!ct_equal(m, f + 81, 16))
		return 0;
	memcpy(h->replay, f + 9, 8);
	memcpy(h->reply, f + 9, 8);
	h->have_replay = 1;
	if (info & 0x1000) {
		if ((klen = unwrap(key + 16, f + 99, dlen, kd)) < 0)
			return 0;
	}
	if ((info & 8) && (info & 0x40)) {
		if (h->installed)
			return send_key(pkt, h, h->ptk, 0x0308 | 2, NULL, NULL, 0) < 0 ? -1 : 0;
		if (memcmp(f + 17, h->anonce, 32) || !klen || !rsn_in(kd, klen, h->ap))
			return -1;
		memcpy(h->ptk, h->tptk, sizeof h->ptk);
		if (send_key(pkt, h, h->ptk, 0x0308 | 2, NULL, NULL, 0) < 0)
			return -1;
		nap(20);
		if (new_key(h->ap->bssid, 0, CCMP, h->ptk + 32, 16, NULL) < 0 || install_gtk(h, kd, klen, f + 65) < 0 ||
		    authorize(h->ap->bssid) < 0)
			return -1;
		h->installed = 1;
		return 1;
	}
	if (!(info & 8) && klen && h->installed) {
		if (send_key(pkt, h, h->ptk, 0x0300 | 2, NULL, NULL, 0) < 0)
			return -1;
		install_gtk(h, kd, klen, f + 65);
	}
	return 0;
}

static void disconnect(void)
{
	struct msg m;
	start(&m, family, CMD_DISCONNECT, 0);
	put32(&m, A_IFINDEX, ifindex);
	put32(&m, A_REASON_CODE, 3);
	call(&m, NULL, NULL);
}

static void run_dhcp(void)
{
	if (dhcp_pid > 0) {
		kill(dhcp_pid, SIGTERM);
		waitpid(dhcp_pid, NULL, 0);
	}
	if ((dhcp_pid = fork()) == 0) {
		char *av[] = { "dhcp", "-d", ifname, NULL };
		execvp("dhcp", av);
		_exit(127);
	}
}

enum { LOST, NO_ASSOC, NO_KEYS, ASKED };

static int session(const struct bss *ap, const struct net *net)
{
	struct msg m;
	struct hs h;
	struct sockaddr_ll sl;
	const unsigned char *tb[81];
	size_t tl[81];
	int pkt, assoc = 0, keyed = ap->sec != WPA2, up = 0, r;
	time_t limit = time(NULL) + 15;
	memset(&h, 0, sizeof h);
	h.ap = ap;
	h.pmk = net->psk;
	memcpy(h.ie, "\x30\x14\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x02\x00\x00", 22);
	h.ie[7] = ap->group & 0xff;
	pkt = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, htons(0x888e));
	memset(&sl, 0, sizeof sl);
	sl.sll_family = AF_PACKET;
	sl.sll_protocol = htons(0x888e);
	sl.sll_ifindex = ifindex;
	if (pkt < 0 || bind(pkt, (struct sockaddr *)&sl, sizeof sl) < 0)
		die("eapol: %s", strerror(errno));
	start(&m, family, CMD_CONNECT, 0);
	put32(&m, A_IFINDEX, ifindex);
	put(&m, A_SSID, ap->ssid, ap->ssid_len);
	put(&m, A_MAC, ap->bssid, 6);
	put32(&m, A_WIPHY_FREQ, ap->freq);
	put32(&m, A_AUTH_TYPE, 0);
	if (ap->sec == WPA2) {
		put(&m, A_IE, h.ie, sizeof h.ie);
		put32(&m, A_WPA_VERSIONS, 2);
		put32(&m, A_PAIRWISE, CCMP);
		put32(&m, A_GROUP, ap->group);
		put32(&m, A_AKM, PSK);
		put(&m, A_CONTROL_PORT, "", 0);
		put(&m, A_PRIVACY, "", 0);
	}
	if ((r = call(&m, NULL, NULL)) == -EALREADY || r == -EBUSY) {
		disconnect();
		sleep(1);
		r = call(&m, NULL, NULL);
	}
	if (r < 0) {
		close(pkt);
		return NO_ASSOC;
	}
	for (;;) {
		struct pollfd p[2] = { { ev, POLLIN, 0 }, { pkt, POLLIN, 0 } };
		if (stop || reload) {
			disconnect();
			close(pkt);
			return ASKED;
		}
		if (!up && time(NULL) > limit) {
			disconnect();
			close(pkt);
			return h.got1 ? NO_KEYS : NO_ASSOC;
		}
		if (poll(p, 2, 1000) <= 0)
			continue;
		if ((p[0].revents | p[1].revents) & (POLLERR | POLLHUP | POLLNVAL)) {
			disconnect();
			close(pkt);
			return up ? LOST : NO_ASSOC;
		}
		if (p[1].revents) {
			r = ap->sec == WPA2 ? eapol(pkt, &h) : 0;
			if (r < 0) {
				disconnect();
				close(pkt);
				return h.installed ? LOST : NO_KEYS;
			}
			if (r == 1)
				keyed = 1;
			if (ap->sec != WPA2) {
				unsigned char junk[64];
				recv(pkt, junk, sizeof junk, 0);
			}
		}
		if (p[0].revents) {
			r = event(0, tb, tl);
			if (r == CMD_CONNECT) {
				if (!tb[A_STATUS_CODE] || (tb[A_STATUS_CODE][0] | tb[A_STATUS_CODE][1] << 8)) {
					close(pkt);
					return NO_ASSOC;
				}
				assoc = 1;
				limit = time(NULL) + 10;
			} else if (r == CMD_DISCONNECT) {
				close(pkt);
				return up ? LOST : h.got1 && !h.installed ? NO_KEYS : NO_ASSOC;
			}
		}
		if (assoc && keyed && !up) {
			up = 1;
			status("connected", net->ssid);
			run_dhcp();
		}
	}
}

static void on_signal(int s)
{
	if (s == SIGHUP)
		reload = 1;
	else
		stop = 1;
}

static int daemon_alive(void)
{
	char path[64], comm[32] = "", num[16] = "";
	int pid, fd = open(PIDFILE, O_RDONLY);
	if (fd < 0)
		return 0;
	if (read(fd, num, sizeof num - 1) < 0)
		num[0] = 0;
	close(fd);
	pid = atoi(num);
	if (pid <= 0)
		return 0;
	snprintf(path, sizeof path, "/proc/%d/comm", pid);
	if ((fd = open(path, O_RDONLY)) < 0)
		return 0;
	if (read(fd, comm, sizeof comm - 1) < 0)
		comm[0] = 0;
	close(fd);
	return strncmp(comm, "wifi\n", 5) ? 0 : pid;
}

static void daemon_loop(void)
{
	struct net nets[32];
	int n, i, j, fails[32] = { 0 };
	while (!stop) {
		struct bss *best = NULL;
		struct net *bn = NULL;
		int r;
		if (reload)
			memset(fails, 0, sizeof fails);
		reload = 0;
		n = read_conf(nets, 32);
		if (!n) {
			status("off", "");
			break;
		}
		if (scan(nets, n) < 0) {
			sleep(2);
			continue;
		}
		for (i = 0; i < nfound; i++)
			for (j = 0; j < n; j++)
				if ((int)strlen(nets[j].ssid) == found[i].ssid_len &&
				    !memcmp(nets[j].ssid, found[i].ssid, found[i].ssid_len) &&
				    (nets[j].open ? found[i].sec == OPEN : found[i].sec == WPA2) && fails[j] < 3 &&
				    (!best || found[i].signal > best->signal)) {
					best = &found[i];
					bn = &nets[j];
				}
		if (!best) {
			status("searching", nets[0].ssid);
			for (i = 0; i < 15 && !reload && !stop; i++)
				sleep(1);
			if (reload)
				memset(fails, 0, sizeof fails);
			continue;
		}
		status("connecting", bn->ssid);
		r = session(best, bn);
		if (r == ASKED) {
			memset(fails, 0, sizeof fails);
			continue;
		}
		if (r == NO_KEYS)
			status("rejected", bn->ssid);
		else if (r == NO_ASSOC)
			status("unreachable", bn->ssid);
		else
			status("lost", bn->ssid);
		if (r == NO_KEYS)
			fails[bn - nets]++;
		else
			fails[bn - nets] = 0;
		sleep(2);
	}
	if (dhcp_pid > 0) {
		kill(dhcp_pid, SIGTERM);
		waitpid(dhcp_pid, NULL, 0);
	}
	status("off", "");
	unlink(PIDFILE);
}

static void start_daemon(void)
{
	int pid = daemon_alive(), fd;
	FILE *f;
	if (pid) {
		kill(pid, SIGHUP);
		return;
	}
	if ((pid = fork()) < 0)
		die("fork: %s", strerror(errno));
	if (pid) {
		int t;
		waitpid(pid, NULL, 0);
		for (t = 0; t < 40 && !daemon_alive(); t++)
			nap(50);
		return;
	}
	if (fork())
		_exit(0);
	setsid();
	{
		struct sigaction sa;
		int lk = open(PIDFILE ".lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		if (lk < 0 || flock(lk, LOCK_EX | LOCK_NB) < 0)
			_exit(0);
		memset(&sa, 0, sizeof sa);
		sa.sa_handler = on_signal;
		sigaction(SIGHUP, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);
	}
	if ((fd = open("/dev/null", O_RDWR)) >= 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}
	if ((f = fopen(PIDFILE ".new", "w"))) {
		fprintf(f, "%d\n", getpid());
		if (!fclose(f))
			rename(PIDFILE ".new", PIDFILE);
	}
	daemon_loop();
	_exit(0);
}

static int find_ssid(const char *ssid)
{
	int i, best = -1, sl = strlen(ssid);
	for (i = 0; i < nfound; i++)
		if (found[i].ssid_len == sl && !memcmp(found[i].ssid, ssid, sl) && (best < 0 || found[i].signal > found[best].signal))
			best = i;
	return best;
}

static int ipv4(char *out, size_t n)
{
	struct ifreq r;
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), ok;
	if (fd < 0)
		return 0;
	memset(&r, 0, sizeof r);
	snprintf(r.ifr_name, sizeof r.ifr_name, "%s", ifname);
	ok = ioctl(fd, SIOCGIFADDR, &r) == 0 &&
	     inet_ntop(AF_INET, &((struct sockaddr_in *)&r.ifr_addr)->sin_addr, out, n);
	close(fd);
	return ok;
}

static void read_status(char *st, size_t n)
{
	int fd = open(STATUS, O_RDONLY);
	ssize_t r = fd < 0 ? -1 : read(fd, st, n - 1);
	if (fd >= 0)
		close(fd);
	st[r > 0 ? r : 0] = 0;
	if (!daemon_alive())
		*st = 0;
	st[strcspn(st, "\n")] = 0;
}

static int show_status(void)
{
	char st[128], ip[INET_ADDRSTRLEN];
	struct net nets[32];
	int n = read_conf(nets, 32), i;
	read_status(st, sizeof st);
	for (i = 0; st[i]; i++)
		if ((unsigned char)st[i] < 32 || st[i] == 127)
			st[i] = '?';
	if (!strncmp(st, "connected ", 10))
		printf("Connected to %s on %s, address %s\n", st + 10, ifname, ipv4(ip, sizeof ip) ? ip : "not yet given");
	else if (*st)
		printf("Not connected (%s)\n", st);
	else
		printf("Not connected\n");
	if (n)
		printf("Saved networks:");
	for (i = 0; i < n; i++)
		printf(" %s%s", nets[i].ssid, i + 1 < n ? "," : "\n");
	return 0;
}

static int connect_to(const char *ssid);

static int unique(int *idx)
{
	int i, j, n = 0;
	qsort(found, nfound, sizeof *found, by_signal);
	for (i = 0; i < nfound; i++) {
		for (j = 0; j < i; j++)
			if (found[j].ssid_len == found[i].ssid_len && !memcmp(found[j].ssid, found[i].ssid, found[i].ssid_len))
				break;
		if (j == i && found[i].ssid_len)
			idx[n++] = i;
	}
	return n;
}

static int menu(void)
{
	char st[128], line[32], ssid[33];
	struct net nets[32];
	int idx[128], n, ns = read_conf(nets, 32), k, i, pick;
	read_status(st, sizeof st);
	printf("Looking for networks...\n");
	if (scan(NULL, 0) < 0)
		die("scan failed: %s", strerror(errno));
	if (!(n = unique(idx))) {
		printf("No network in range.\n");
		return 0;
	}
	for (k = 0; k < n; k++) {
		struct bss *b = &found[idx[k]];
		int bars = b->signal >= -55 ? 4 : b->signal >= -67 ? 3 : b->signal >= -78 ? 2 : 1, cur, saved = 0;
		memcpy(ssid, b->ssid, b->ssid_len);
		ssid[b->ssid_len] = 0;
		cur = !strncmp(st, "connected ", 10) && !strcmp(st + 10, ssid);
		for (i = 0; i < ns; i++)
			saved |= !strcmp(nets[i].ssid, ssid);
		printf("%3d  %.*s%.*s  %-6s  ", k + 1, bars, "####", 4 - bars, "....",
		       b->sec == OPEN ? "open" : b->sec == WPA2 ? "locked" : "-");
		show_ssid(b->ssid, b->ssid_len);
		printf("%s", cur ? "  (connected)" : saved ? "  (saved)" : "");
		if (b->why)
			printf("  (%s)", b->why);
		putchar('\n');
	}
	printf("Network to join (number, Enter to quit): ");
	fflush(stdout);
	if (!fgets(line, sizeof line, stdin) || line[0] == '\n')
		return 0;
	pick = atoi(line);
	if (pick < 1 || pick > n)
		die("%s", "no network with that number");
	memcpy(ssid, found[idx[pick - 1]].ssid, found[idx[pick - 1]].ssid_len);
	ssid[found[idx[pick - 1]].ssid_len] = 0;
	if (strlen(ssid) != (size_t)found[idx[pick - 1]].ssid_len)
		die("%s", "this network name cannot be typed: use wifi connect from a script");
	if (!strncmp(st, "connected ", 10) && !strcmp(st + 10, ssid)) {
		printf("Already connected to %s\n", ssid);
		return 0;
	}
	return connect_to(ssid);
}

static int list(void)
{
	char st[128] = "";
	int i, j, fd;
	if ((fd = open(STATUS, O_RDONLY)) >= 0) {
		ssize_t n = read(fd, st, sizeof st - 1);
		close(fd);
		st[n > 0 ? n : 0] = 0;
		if (daemon_alive() && *st)
			printf("%s: %s", ifname, st);
	}
	if (scan(NULL, 0) < 0)
		die("scan failed: %s", strerror(errno));
	qsort(found, nfound, sizeof *found, by_signal);
	for (i = 0; i < nfound; i++) {
		for (j = 0; j < i; j++)
			if (found[j].ssid_len == found[i].ssid_len && !memcmp(found[j].ssid, found[i].ssid, found[i].ssid_len))
				break;
		if (j < i)
			continue;
		printf("%4d dBm  %-5s  ", found[i].signal, found[i].sec == OPEN ? "open" : found[i].sec == WPA2 ? "WPA2" : "-");
		show_ssid(found[i].ssid, found[i].ssid_len);
		if (found[i].why)
			printf("  (%s)", found[i].why);
		putchar('\n');
	}
	if (!nfound)
		printf("no network in range\n");
	return 0;
}

static int table(void)
{
	char st[128], ssid[33];
	struct net nets[32];
	int idx[128], n, ns = read_conf(nets, 32), k, i, saved;
	read_status(st, sizeof st);
	if (scan(NULL, 0) < 0)
		die("scan failed: %s", strerror(errno));
	n = unique(idx);
	for (k = 0; k < n; k++) {
		struct bss *b = &found[idx[k]];
		memcpy(ssid, b->ssid, b->ssid_len);
		ssid[b->ssid_len] = 0;
		for (i = 0; i < b->ssid_len && (unsigned char)ssid[i] >= 32 && ssid[i] != 127; i++)
			;
		if (i < b->ssid_len || b->sec == NOPE)
			continue;
		for (saved = i = 0; i < ns; i++)
			saved |= !strcmp(nets[i].ssid, ssid);
		printf("%d\t%s\t%s\t%s\n", b->signal, b->sec == OPEN ? "open" : "locked",
		       !strncmp(st, "connected ", 10) && !strcmp(st + 10, ssid) ? "connected" : saved ? "saved" : "new", ssid);
	}
	return 0;
}

static int forget(const char *ssid, int quiet)
{
	struct net nets[32];
	int n = read_conf(nets, 32), i, k = 0;
	for (i = 0; i < n; i++)
		if (strcmp(nets[i].ssid, ssid))
			nets[k++] = nets[i];
	if (k == n) {
		if (!quiet)
			fprintf(stderr, "wifi: %s is not a saved network\n", ssid);
		return 1;
	}
	if (write_conf(nets, k) < 0)
		die("cannot write " CONF ": %s", strerror(errno));
	i = daemon_alive();
	if (i)
		kill(i, k ? SIGHUP : SIGTERM);
	return 0;
}

static int ask_password(char *pass, size_t n)
{
	size_t len = 0;
	char ch;
	ssize_t r;
	if (isatty(0))
		return account_ask("Password of the network: ", pass, n);
	while ((r = read(0, &ch, 1)) == 1 && ch != '\n')
		if (len + 1 < n)
			pass[len++] = ch;
	pass[len] = 0;
	return r == 1 || len ? 0 : -1;
}

static int connect_to(const char *ssid)
{
	struct net nets[32], one;
	char pass[128], st[128];
	int n, i, j, b, t, known;
	if (!*ssid || strlen(ssid) > 32 || strchr(ssid, '\n'))
		die("%s", "a network name has 1 to 32 characters");
	memset(&one, 0, sizeof one);
	strcpy(one.ssid, ssid);
	one.open = 1;
	if (scan(&one, 1) < 0)
		die("scan failed: %s", strerror(errno));
	if ((b = find_ssid(ssid)) < 0)
		die("no network named %s in range", ssid);
	if (found[b].sec == NOPE)
		die("%s", found[b].why);
	n = read_conf(nets, 31);
	for (i = 0; i < n && strcmp(nets[i].ssid, ssid); i++)
		;
	known = i < n && nets[i].open == (found[b].sec == OPEN);
	if (known)
		one = nets[i];
	else if (found[b].sec == WPA2) {
		one.open = 0;
		for (;;) {
			size_t l;
			if (ask_password(pass, sizeof pass) < 0)
				return 1;
			l = strlen(pass);
			if (l == 64 && strspn(pass, "0123456789abcdefABCDEF") == 64) {
				for (j = 0; j < 32; j++)
					one.psk[j] = hexbyte(pass + 2 * j);
				break;
			}
			if (l >= 8 && l <= 63) {
				pbkdf2(pass, ssid, one.psk);
				break;
			}
			fprintf(stderr, "a Wi-Fi password has 8 to 63 characters\n");
		}
		wipe(pass, sizeof pass);
	}
	if (i == n)
		n++;
	for (; i > 0; i--)
		nets[i] = nets[i - 1];
	nets[0] = one;
	if (write_conf(nets, n) < 0)
		die("cannot write " CONF ": %s", strerror(errno));
	status("asked", ssid);
	start_daemon();
	printf("Connecting to %s...\n", ssid);
	fflush(stdout);
	for (t = 0; t < 60; t++) {
		int fd = open(STATUS, O_RDONLY);
		ssize_t r = fd < 0 ? -1 : read(fd, st, sizeof st - 1);
		if (fd >= 0)
			close(fd);
		st[r > 0 ? r : 0] = 0;
		st[strcspn(st, "\n")] = 0;
		if (!strchr(st, ' ') || strcmp(strchr(st, ' ') + 1, ssid))
			*st = 0;
		if (!strncmp(st, "connected ", 10)) {
			char ip[INET_ADDRSTRLEN];
			for (t = 0; t < 30 && !ipv4(ip, sizeof ip); t++)
				nap(500);
			if (t < 30)
				printf("Connected to %s, address %s\n", ssid, ip);
			else
				printf("Connected to %s; no address yet, see wifi status in a moment\n", ssid);
			return 0;
		}
		if (!strncmp(st, "rejected ", 9)) {
			forget(ssid, 1);
			fprintf(stderr, "wifi: the network refused the key exchange: wrong password?\n");
			return 1;
		}
		if (!strncmp(st, "unreachable ", 12) && t > 20)
			break;
		nap(500);
	}
	if (known || strncmp(st, "unreachable ", 12)) {
		fprintf(stderr, "wifi: %s does not answer; still trying in the background\n", ssid);
	} else {
		forget(ssid, 1);
		fprintf(stderr, "wifi: %s does not answer; it was not saved\n", ssid);
	}
	return 1;
}

int main(int argc, char **argv)
{
	const char *iface = NULL;
	int i = 1, fd;
	if (argc > 2 && !strcmp(argv[1], "-i")) {
		iface = argv[2];
		i = 3;
	}
	if (i < argc && !strcmp(argv[i], "--help")) {
		printf("usage: wifi [-i IFACE] [connect NAME | forget NAME | list | status | off | -b]\n"
		       "  wifi                choose a network in range and join it (only lists them in a script)\n"
		       "  wifi connect NAME   join a network and remember it\n"
		       "  wifi list           networks in range, for scripts: signal, open or locked, connected, saved or new, name\n"
		       "  wifi status         the network in use and the address\n"
		       "  wifi forget NAME    forget a network\n"
		       "  wifi off            disconnect\n");
		return 0;
	}
	if (geteuid()) {
		char **a = calloc(argc + 2, sizeof *a);
		if (!a)
			die("%s", "out of memory");
		a[0] = "doas";
		memcpy(a + 1, argv, argc * sizeof *a);
		execvp("doas", a);
		die("%s", "needs root: run it as root");
	}
	for (fd = 3; fd < 256; fd++)
		close(fd);
	if (chdir("/") < 0)
		die("cannot go to /: %s", strerror(errno));
	if (i < argc && !strcmp(argv[i], "forget") && i + 2 == argc)
		return forget(argv[i + 1], 0);
	if (i < argc && !strcmp(argv[i], "off") && i + 1 == argc) {
		int pid = daemon_alive();
		if (pid)
			kill(pid, SIGTERM);
		return 0;
	}
	if (i + 1 == argc && !strcmp(argv[i], "-b")) {
		struct net nets[1];
		int t;
		if (!read_conf(nets, 1))
			return 0;
		for (t = 0; t < 20 && !iface && !has_wireless(); t++)
			nap(500);
		open_nl(iface);
		start_daemon();
		return 0;
	}
	open_nl(iface);
	if (i == argc)
		return isatty(0) && isatty(1) ? menu() : list();
	if (!strcmp(argv[i], "list") && i + 1 == argc)
		return table();
	if (!strcmp(argv[i], "status") && i + 1 == argc)
		return show_status();
	if (!strcmp(argv[i], "connect") && i + 2 == argc)
		return connect_to(argv[i + 1]);
	fprintf(stderr, "usage: wifi [-i IFACE] [connect NAME | forget NAME | list | status | off | -b]\n");
	return 2;
}
