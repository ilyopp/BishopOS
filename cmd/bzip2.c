#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GROUP 50
#define MAXLEN 20

static const char *prog;
static int in, out, eof, to_stdout, keep, force, test, quiet;
static unsigned char ibuf[65536], obuf[65536];
static size_t ipos, ilen, olen;
static uint64_t acc;
static int nbits, bad;
static uint32_t crctab[256], *tt;

static int fail(const char *what)
{
	if (!bad)
		dprintf(2, "%s: %s\n", prog, what);
	bad = 1;
	return -1;
}

static unsigned bits(int n)
{
	unsigned v;
	while (nbits < n) {
		if (ipos == ilen) {
			ssize_t r = eof ? 0 : read(in, ibuf, sizeof ibuf);
			if (r <= 0) {
				eof = 1;
				fail("unexpected end of file");
				return 0;
			}
			ilen = r;
			ipos = 0;
		}
		acc = acc << 8 | ibuf[ipos++];
		nbits += 8;
	}
	v = (unsigned)(acc >> (nbits - n)) & (n == 32 ? 0xffffffffu : (1u << n) - 1);
	nbits -= n;
	return v;
}

static int flush(void)
{
	size_t o = 0;
	while (!test && o < olen) {
		ssize_t w = write(out, obuf + o, olen - o);
		if (w <= 0) {
			dprintf(2, "%s: write error: %s\n", prog, strerror(errno));
			bad = 1;
			return -1;
		}
		o += w;
	}
	olen = 0;
	return 0;
}

struct table {
	int min, max;
	int limit[MAXLEN + 2], base[MAXLEN + 2];
	unsigned short perm[258];
};

static int make_table(struct table *t, const unsigned char *len, int n)
{
	int count[MAXLEN + 2] = { 0 }, i, l, p = 0, code = 0;
	t->min = MAXLEN;
	t->max = 0;
	for (i = 0; i < n; i++) {
		count[len[i]]++;
		if (len[i] < t->min)
			t->min = len[i];
		if (len[i] > t->max)
			t->max = len[i];
	}
	for (l = t->min; l <= t->max; l++)
		for (i = 0; i < n; i++)
			if (len[i] == l)
				t->perm[p++] = i;
	for (l = t->min, p = 0; l <= t->max; l++) {
		t->base[l] = p - code;
		code += count[l];
		p += count[l];
		if (code > 1 << l)
			return -1;
		t->limit[l] = code - 1;
		code <<= 1;
	}
	return 0;
}

static int symbol(const struct table *t)
{
	int l = t->min, v = bits(l);
	while (!bad) {
		if (v <= t->limit[l])
			return t->perm[v + t->base[l]];
		if (++l > t->max)
			break;
		v = v << 1 | bits(1);
	}
	return -1;
}

static int block(int max, uint32_t *stream)
{
	unsigned char map[256], mtf[6], sel[18002], len[258], front[256];
	static struct table tab[6];
	uint32_t want = bits(32), crc = 0xffffffffu, origin, cum[256], pos, total;
	int used, nmap = 0, ngroups, nsel, i, j, g, n = 0, run = 0, weight = 1, left = 0, which = 0, eob, count[256] = { 0 }, rep, prev;
	if (bits(1))
		return fail("randomised blocks are not supported");
	origin = bits(24);
	used = bits(16);
	for (i = 0; i < 16; i++)
		if (used & 0x8000 >> i) {
			int part = bits(16);
			for (j = 0; j < 16; j++)
				if (part & 0x8000 >> j)
					map[nmap++] = i * 16 + j;
		}
	ngroups = bits(3);
	nsel = bits(15);
	if (bad || !nmap || ngroups < 2 || ngroups > 6 || !nsel)
		return fail("damaged data");
	for (i = 0; i < 6; i++)
		mtf[i] = i;
	for (i = 0; i < nsel; i++) {
		unsigned char v;
		for (j = 0; bits(1); j++)
			if (bad || j >= ngroups - 1)
				return fail("damaged data");
		v = mtf[j];
		memmove(mtf + 1, mtf, j);
		mtf[0] = v;
		if (i < (int)sizeof sel)
			sel[i] = v;
	}
	if (nsel > (int)sizeof sel)
		nsel = sizeof sel;
	for (g = 0; g < ngroups; g++) {
		int l = bits(5);
		for (i = 0; i < nmap + 2; i++) {
			while (!bad && bits(1))
				l += bits(1) ? -1 : 1;
			if (bad || l < 1 || l > MAXLEN)
				return fail("damaged data");
			len[i] = l;
		}
		if (make_table(&tab[g], len, nmap + 2) < 0)
			return fail("damaged data");
	}
	eob = nmap + 1;
	memcpy(front, map, nmap);
	for (;;) {
		int s;
		if (!left) {
			if (which >= nsel)
				return fail("damaged data");
			g = sel[which++];
			left = GROUP;
		}
		left--;
		if ((s = symbol(&tab[g])) < 0)
			return fail("damaged data");
		if (s <= 1) {
			if (weight > max)
				return fail("damaged data");
			run += weight << s;
			weight <<= 1;
			continue;
		}
		if (run) {
			if (run > max - n)
				return fail("damaged data");
			count[front[0]] += run;
			while (run) {
				tt[n++] = front[0];
				run--;
			}
			weight = 1;
		}
		if (s == eob)
			break;
		if (n >= max || s - 1 >= nmap)
			return fail("damaged data");
		{
			unsigned char v = front[s - 1];
			memmove(front + 1, front, s - 1);
			front[0] = v;
			count[v]++;
			tt[n++] = v;
		}
	}
	if (origin >= (uint32_t)n)
		return fail("damaged data");
	for (i = 0, total = 0; i < 256; i++) {
		cum[i] = total;
		total += count[i];
	}
	for (i = 0; i < n; i++)
		tt[cum[tt[i] & 255]++] |= (uint32_t)i << 8;
	pos = tt[origin] >> 8;
	for (i = 0, rep = 0, prev = -1; i < n; i++) {
		int c = tt[pos] & 255, times = 1;
		pos = tt[pos] >> 8;
		if (rep == 4) {
			times = c;
			c = prev;
			rep = 0;
		} else if (c == prev)
			rep++;
		else {
			prev = c;
			rep = 1;
		}
		while (times--) {
			crc = crc << 8 ^ crctab[crc >> 24 ^ c];
			obuf[olen++] = c;
			if (olen == sizeof obuf && flush() < 0)
				return -1;
		}
	}
	if (~crc != want)
		return fail("checksum error");
	*stream = (*stream << 1 | *stream >> 31) ^ want;
	return 0;
}

static int stream(void)
{
	uint32_t crc = 0;
	int level;
	if (bits(8) != 'B' || bits(8) != 'Z' || bits(8) != 'h' || (level = bits(8) - '0') < 1 || level > 9)
		return fail("not in bzip2 format");
	for (;;) {
		unsigned a = bits(24), b = bits(24);
		if (bad)
			return -1;
		if (a == 0x314159 && b == 0x265359) {
			if (block(level * 100000, &crc) < 0)
				return -1;
		} else if (a == 0x177245 && b == 0x385090) {
			if (bits(32) != crc)
				return fail("checksum error");
			nbits -= nbits % 8;
			return 0;
		} else
			return fail("damaged data");
	}
}

static int decode(void)
{
	eof = bad = nbits = 0;
	ipos = ilen = olen = 0;
	do {
		if (stream() < 0) {
			flush();
			return -1;
		}
		if (!nbits && ipos == ilen) {
			ssize_t r = read(in, ibuf, sizeof ibuf);
			ilen = r > 0 ? r : 0;
			ipos = 0;
		}
	} while (nbits || ipos < ilen);
	return flush();
}

static int file(const char *name)
{
	char *to = NULL;
	size_t l = strlen(name);
	struct stat st;
	int r;
	if (!strcmp(name, "-")) {
		in = 0;
		out = 1;
		return decode();
	}
	if ((in = open(name, O_RDONLY | O_CLOEXEC)) < 0 || fstat(in, &st) < 0) {
		dprintf(2, "%s: %s: %s\n", prog, name, strerror(errno));
		return -1;
	}
	out = 1;
	if (!to_stdout && !test) {
		int tar = l > 5 && !strcmp(name + l - 5, ".tbz2");
		if (!tar && (l < 5 || strcmp(name + l - 4, ".bz2"))) {
			dprintf(2, "%s: %s: unknown suffix, ignored\n", prog, name);
			close(in);
			return -1;
		}
		to = malloc(l + 1);
		if (!to)
			exit(1);
		memcpy(to, name, l + 1);
		strcpy(to + l - (tar ? 5 : 4), tar ? ".tar" : "");
		if ((out = open(to, O_WRONLY | O_CREAT | O_CLOEXEC | (force ? O_TRUNC : O_EXCL), 0600)) < 0) {
			dprintf(2, "%s: %s: %s\n", prog, to, strerror(errno));
			close(in);
			free(to);
			return -1;
		}
	}
	r = decode();
	close(in);
	if (to) {
		fchmod(out, st.st_mode & 0777);
		if (close(out) < 0)
			r = -1;
		if (r < 0)
			unlink(to);
		else if (!keep)
			unlink(name);
		free(to);
	}
	if (test && !r && !quiet)
		dprintf(2, "%s: ok\n", name);
	return r;
}

int main(int argc, char **argv)
{
	int i, j, n = 0, expand = 0, ends = 0, ret = 0;
	char *slash = strrchr(argv[0], '/');
	prog = slash ? slash + 1 : argv[0];
	if (!strcmp(prog, "bunzip2"))
		expand = 1;
	else if (!strcmp(prog, "bzcat"))
		expand = to_stdout = 1;
	for (i = 1; i < argc; i++) {
		if (ends || argv[i][0] != '-' || !argv[i][1]) {
			argv[++n] = argv[i];
			continue;
		}
		if (!strcmp(argv[i], "--")) {
			ends = 1;
			continue;
		}
		for (j = 1; argv[i][j]; j++)
			switch (argv[i][j]) {
			case 'd': expand = 1; break;
			case 'c': to_stdout = 1; break;
			case 'k': keep = 1; break;
			case 'f': force = 1; break;
			case 't': test = expand = 1; break;
			case 'q': quiet = 1; break;
			case 's': case 'v': break;
			default:
				dprintf(2, "usage: bzip2 -d [-cfkqt] [file...]\n");
				return 1;
			}
	}
	if (!expand) {
		dprintf(2, "%s: compressing is not supported, use gzip\n", prog);
		return 1;
	}
	for (i = 0; i < 256; i++) {
		uint32_t c = (uint32_t)i << 24;
		for (j = 0; j < 8; j++)
			c = c & 0x80000000u ? c << 1 ^ 0x04c11db7u : c << 1;
		crctab[i] = c;
	}
	if (!(tt = malloc(900000 * sizeof *tt)))
		return 1;
	if (!n)
		return file("-") < 0;
	for (i = 1; i <= n; i++)
		if (file(argv[i]) < 0)
			ret = 1;
	return ret;
}
