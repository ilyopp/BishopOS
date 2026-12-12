#include <arpa/inet.h>
#include <curve25519.h>
#include <fcntl.h>
#include <hash.h>
#include <pk.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <x509.h>

struct der {
	const unsigned char *p, *end;
};

static int get(struct der *d, int tag, struct der *out, const unsigned char **start)
{
	const unsigned char *p = d->p;
	size_t len = 0;
	int n;
	if (d->end - p < 2 || (tag >= 0 && *p != tag))
		return -1;
	if (start)
		*start = p;
	p++;
	if (*p < 0x80) {
		len = *p++;
	} else {
		n = *p++ & 0x7f;
		if (n < 1 || n > 4 || d->end - p < n)
			return -1;
		while (n--)
			len = len << 8 | *p++;
		if (len < 0x80)
			return -1;
	}
	if ((size_t)(d->end - p) < len)
		return -1;
	out->p = p;
	out->end = p + len;
	d->p = p + len;
	return 0;
}

static int peek(const struct der *d)
{
	return d->p < d->end ? *d->p : -1;
}

static int oid_is(const struct der *o, const char *hex)
{
	size_t n = strlen(hex) / 2, i;
	if ((size_t)(o->end - o->p) != n)
		return 0;
	for (i = 0; i < n; i++) {
		unsigned v = 0;
		int k;
		for (k = 0; k < 2; k++) {
			char c = hex[2 * i + k];
			v = v << 4 | (c <= '9' ? c - '0' : c - 'a' + 10);
		}
		if (o->p[i] != v)
			return 0;
	}
	return 1;
}

static int digits(const unsigned char *p, int n)
{
	int v = 0;
	while (n--) {
		if (*p < '0' || *p > '9')
			return -1;
		v = v * 10 + (*p++ - '0');
	}
	return v;
}

static int get_time(struct der *d, long long *out)
{
	struct der t;
	struct tm tm;
	int tag = peek(d), y;
	const unsigned char *p;
	if (get(d, tag, &t, NULL) || (tag != 0x17 && tag != 0x18))
		return -1;
	p = t.p;
	if (tag == 0x17) {
		if (t.end - p != 13 || p[12] != 'Z' || (y = digits(p, 2)) < 0)
			return -1;
		y += y < 50 ? 2000 : 1900;
		p += 2;
	} else {
		if (t.end - p != 15 || p[14] != 'Z' || (y = digits(p, 4)) < 0)
			return -1;
		p += 4;
	}
	memset(&tm, 0, sizeof tm);
	tm.tm_year = y - 1900;
	tm.tm_mon = digits(p, 2) - 1;
	tm.tm_mday = digits(p + 2, 2);
	tm.tm_hour = digits(p + 4, 2);
	tm.tm_min = digits(p + 6, 2);
	tm.tm_sec = digits(p + 8, 2);
	if (tm.tm_mon < 0 || tm.tm_mon > 11 || tm.tm_mday < 1 || tm.tm_mday > 31 || tm.tm_hour < 0 || tm.tm_hour > 23 ||
	    tm.tm_min < 0 || tm.tm_min > 59 || tm.tm_sec < 0 || tm.tm_sec > 60)
		return -1;
	*out = timegm(&tm);
	return 0;
}

static int sig_algorithm(struct der *d, int *alg)
{
	struct der a, o;
	if (get(d, 0x30, &a, NULL) || get(&a, 0x06, &o, NULL))
		return -1;
	if (oid_is(&o, "2a864886f70d01010b"))
		*alg = SIG_RSA_PKCS1_SHA256;
	else if (oid_is(&o, "2a864886f70d01010c"))
		*alg = SIG_RSA_PKCS1_SHA384;
	else if (oid_is(&o, "2a864886f70d01010d"))
		*alg = SIG_RSA_PKCS1_SHA512;
	else if (oid_is(&o, "2a8648ce3d040302"))
		*alg = SIG_ECDSA_P256_SHA256;
	else if (oid_is(&o, "2a8648ce3d040303"))
		*alg = SIG_ECDSA_P384_SHA384;
	else if (oid_is(&o, "2a8648ce3d040304"))
		*alg = SIG_ECDSA_SHA512;
	else if (oid_is(&o, "2b6570"))
		*alg = SIG_ED25519;
	else
		*alg = 0;
	return 0;
}

static int bitstring(struct der *d, const unsigned char **p, size_t *len)
{
	struct der b;
	if (get(d, 0x03, &b, NULL) || b.p == b.end || *b.p != 0)
		return -1;
	*p = b.p + 1;
	*len = b.end - b.p - 1;
	return 0;
}

static int spki(struct der *d, struct x509 *c)
{
	struct der s, a, o, k;
	const unsigned char *bits;
	size_t blen;
	if (get(d, 0x30, &s, NULL) || get(&s, 0x30, &a, NULL) || get(&a, 0x06, &o, NULL) || bitstring(&s, &bits, &blen))
		return -1;
	if (oid_is(&o, "2a864886f70d010101")) {
		struct der key = { bits, bits + blen }, seq, n, e;
		if (get(&key, 0x30, &seq, NULL) || get(&seq, 0x02, &n, NULL) || get(&seq, 0x02, &e, NULL))
			return -1;
		c->key_type = KEY_RSA;
		c->key = n.p, c->keylen = n.end - n.p;
		c->rsa_e = e.p, c->rsa_elen = e.end - e.p;
	} else if (oid_is(&o, "2a8648ce3d0201")) {
		if (get(&a, 0x06, &k, NULL))
			return -1;
		if (oid_is(&k, "2a8648ce3d030107") && blen == 65)
			c->key_type = KEY_P256;
		else if (oid_is(&k, "2b81040022") && blen == 97)
			c->key_type = KEY_P384;
		c->key = bits, c->keylen = blen;
	} else if (oid_is(&o, "2b6570") && blen == 32) {
		c->key_type = KEY_ED25519;
		c->key = bits, c->keylen = blen;
	}
	return 0;
}

static int extensions(struct der *d, struct x509 *c)
{
	struct der wrap, list, ext, oid, val;
	if (get(d, 0xa3, &wrap, NULL) || get(&wrap, 0x30, &list, NULL))
		return -1;
	while (list.p < list.end) {
		int critical = 0;
		if (get(&list, 0x30, &ext, NULL) || get(&ext, 0x06, &oid, NULL))
			return -1;
		if (peek(&ext) == 0x01) {
			struct der b;
			if (get(&ext, 0x01, &b, NULL) || b.end - b.p != 1)
				return -1;
			critical = *b.p != 0;
		}
		if (get(&ext, 0x04, &val, NULL))
			return -1;
		if (oid_is(&oid, "551d13")) {
			struct der seq;
			if (get(&val, 0x30, &seq, NULL))
				return -1;
			if (peek(&seq) == 0x01) {
				struct der b;
				if (get(&seq, 0x01, &b, NULL) || b.end - b.p != 1)
					return -1;
				c->is_ca = *b.p != 0;
			}
			if (peek(&seq) == 0x02) {
				struct der n;
				if (get(&seq, 0x02, &n, NULL) || n.end - n.p != 1 || *n.p > 0x7f)
					return -1;
				c->pathlen = *n.p;
			}
		} else if (oid_is(&oid, "551d0f")) {
			const unsigned char *bits;
			size_t blen;
			struct der b;
			if (get(&val, 0x03, &b, NULL) || b.end - b.p < 2)
				return -1;
			bits = b.p + 1;
			blen = b.end - b.p - 1;
			c->key_usage = bits[0] << 8 | (blen > 1 ? bits[1] : 0);
		} else if (oid_is(&oid, "551d11")) {
			struct der seq;
			const unsigned char *start;
			if (get(&val, 0x30, &seq, &start))
				return -1;
			c->san = seq.p, c->sanlen = seq.end - seq.p;
		} else if (oid_is(&oid, "551d25")) {
			struct der seq, o;
			if (get(&val, 0x30, &seq, NULL))
				return -1;
			c->server_auth = 0;
			while (seq.p < seq.end) {
				if (get(&seq, 0x06, &o, NULL))
					return -1;
				if (oid_is(&o, "2b06010505070301") || oid_is(&o, "551d2500"))
					c->server_auth = 1;
			}
		} else if (critical) {
			return -1;
		}
	}
	return 0;
}

int x509_parse(struct x509 *c, const unsigned char *der, size_t len)
{
	struct der all = { der, der + len }, cert, tbs, n, v;
	const unsigned char *start;
	int alg2;
	memset(c, 0, sizeof *c);
	c->pathlen = -1;
	c->key_usage = -1;
	c->server_auth = 1;
	if (get(&all, 0x30, &cert, &start) || all.p != all.end)
		return -1;
	c->der = der, c->len = len;
	if (get(&cert, 0x30, &tbs, &start))
		return -1;
	c->tbs = start, c->tbslen = tbs.end - start;
	if (sig_algorithm(&cert, &c->sig_alg) || bitstring(&cert, &c->sig, &c->siglen) || cert.p != cert.end)
		return -1;
	if (peek(&tbs) == 0xa0 && get(&tbs, 0xa0, &v, NULL))
		return -1;
	if (get(&tbs, 0x02, &n, NULL) || sig_algorithm(&tbs, &alg2) || alg2 != c->sig_alg)
		return -1;
	if (get(&tbs, 0x30, &n, &start))
		return -1;
	c->issuer = start, c->issuerlen = n.end - start;
	if (get(&tbs, 0x30, &v, NULL) || get_time(&v, &c->not_before) || get_time(&v, &c->not_after))
		return -1;
	if (get(&tbs, 0x30, &n, &start))
		return -1;
	c->subject = start, c->subjectlen = n.end - start;
	if (spki(&tbs, c))
		return -1;
	while (peek(&tbs) == 0x81 || peek(&tbs) == 0x82)
		if (get(&tbs, peek(&tbs), &n, NULL))
			return -1;
	if (peek(&tbs) == 0xa3 && extensions(&tbs, c))
		return -1;
	return tbs.p == tbs.end ? 0 : -1;
}

int x509_public_key(struct x509 *c, const unsigned char *der, size_t len)
{
	struct der d = { der, der + len };
	memset(c, 0, sizeof *c);
	if (spki(&d, c) || d.p != d.end || c->key_type == KEY_NONE)
		return -1;
	return 0;
}

int pubkey_verify(int key_type, const unsigned char *key, size_t keylen, const unsigned char *e, size_t elen, int scheme,
		  const void *msg, size_t msglen, const unsigned char *sig, size_t siglen)
{
	unsigned char d[HASH_MAX];
	int alg = (scheme >> 8) == 4 || scheme == SIG_RSA_PSS_SHA256 ? HASH_SHA256 :
		  (scheme >> 8) == 5 || scheme == SIG_RSA_PSS_SHA384 ? HASH_SHA384 : HASH_SHA512;
	if (scheme == SIG_ED25519)
		return key_type == KEY_ED25519 && siglen == 64 ? ed25519_verify(sig, msg, msglen, key) : -1;
	hash_once(alg, msg, msglen, d);
	switch (scheme) {
	case SIG_RSA_PKCS1_SHA256:
	case SIG_RSA_PKCS1_SHA384:
	case SIG_RSA_PKCS1_SHA512:
	case SIG_RSA_PSS_SHA256:
	case SIG_RSA_PSS_SHA384:
	case SIG_RSA_PSS_SHA512:
		if (key_type != KEY_RSA)
			return -1;
		return rsa_verify(key, keylen, e, elen, (scheme >> 8) == 8, alg, d, sig, siglen);
	case SIG_ECDSA_P256_SHA256:
	case SIG_ECDSA_P384_SHA384:
	case SIG_ECDSA_SHA512:
		if (key_type != KEY_P256 && key_type != KEY_P384)
			return -1;
		return ecdsa_verify(key_type == KEY_P256 ? CURVE_P256 : CURVE_P384, key, keylen, d, hash_size(alg), sig,
				    siglen);
	}
	return -1;
}

int x509_signed_by(const struct x509 *c, const struct x509 *issuer)
{
	if (!c->sig_alg || c->issuerlen != issuer->subjectlen || memcmp(c->issuer, issuer->subject, c->issuerlen))
		return -1;
	return pubkey_verify(issuer->key_type, issuer->key, issuer->keylen, issuer->rsa_e, issuer->rsa_elen, c->sig_alg,
			     c->tbs, c->tbslen, c->sig, c->siglen);
}

static int name_match(const unsigned char *pat, size_t plen, const char *host)
{
	size_t hlen = strlen(host), i;
	if (hlen && host[hlen - 1] == '.')
		hlen--;
	if (plen && pat[plen - 1] == '.')
		plen--;
	if (plen > 2 && pat[0] == '*' && pat[1] == '.') {
		const char *dot = memchr(host, '.', hlen);
		if (!dot || dot == host || memchr(pat + 2, '*', plen - 2) || !memchr(pat + 2, '.', plen - 2))
			return 0;
		pat += 1, plen -= 1;
		hlen -= dot - host;
		host = dot;
	}
	if (plen != hlen)
		return 0;
	for (i = 0; i < plen; i++) {
		unsigned char a = pat[i], b = host[i];
		if (a >= 'A' && a <= 'Z')
			a += 32;
		if (b >= 'A' && b <= 'Z')
			b += 32;
		if (a != b)
			return 0;
	}
	return 1;
}

int x509_check_host(const struct x509 *c, const char *host)
{
	struct der san = { c->san, c->san + c->sanlen }, n;
	struct in_addr ip;
	int is_ip = inet_pton(AF_INET, host, &ip) == 1;
	if (!c->san)
		return -1;
	while (san.p < san.end) {
		int tag = peek(&san);
		if (get(&san, -1, &n, NULL))
			return -1;
		if (tag == 0x82 && !is_ip && name_match(n.p, n.end - n.p, host))
			return 0;
		if (tag == 0x87 && is_ip && n.end - n.p == 4 && !memcmp(n.p, &ip, 4))
			return 0;
	}
	return -1;
}

static int dated(const struct x509 *c, long long now)
{
	return now >= c->not_before && now <= c->not_after;
}

static int anchored(const struct x509 *c, int depth, long long now, const struct x509_store *roots)
{
	int i;
	for (i = 0; i < roots->n; i++) {
		const struct x509 *r = &roots->certs[i];
		if (r->len == c->len && !memcmp(r->der, c->der, c->len))
			return 1;
	}
	for (i = 0; i < roots->n; i++) {
		const struct x509 *r = &roots->certs[i];
		if (!r->is_ca || (r->key_usage >= 0 && !(r->key_usage & 0x0400)) || (r->pathlen >= 0 && r->pathlen < depth))
			continue;
		if (dated(r, now) && !x509_signed_by(c, r))
			return 1;
	}
	return 0;
}

int x509_verify(const struct x509 *chain, int n, const char *host, long long now, const struct x509_store *roots)
{
	const struct x509 *cur;
	int depth, used = 1;
	if (n < 1)
		return X509_BAD_CERT;
	cur = &chain[0];
	if (!dated(cur, now))
		return X509_EXPIRED;
	if (!host || x509_check_host(cur, host))
		return X509_BAD_HOST;
	if (!cur->server_auth || (cur->key_usage >= 0 && !(cur->key_usage & 0x8000)))
		return X509_BAD_USAGE;
	for (depth = 0; depth < 10; depth++) {
		int i, found = -1;
		if (anchored(cur, depth, now, roots))
			return X509_OK;
		for (i = 1; i < n && found < 0; i++) {
			const struct x509 *c = &chain[i];
			if (!(used & 1 << i) && !x509_signed_by(cur, c))
				found = i;
		}
		if (found < 0)
			return X509_UNTRUSTED;
		cur = &chain[found];
		used |= 1 << found;
		if (!cur->is_ca || (cur->key_usage >= 0 && !(cur->key_usage & 0x0400)) ||
		    (cur->pathlen >= 0 && cur->pathlen < depth))
			return X509_NOT_CA;
		if (!dated(cur, now))
			return X509_EXPIRED;
	}
	return X509_UNTRUSTED;
}

const char *x509_error(int e)
{
	static const char *const msg[] = { "ok",
					   "malformed certificate",
					   "certificate expired or not yet valid",
					   "certificate does not match the host name",
					   "certificate is not signed by a trusted authority",
					   "bad certificate signature",
					   "issuer is not a certificate authority",
					   "out of memory",
					   "certificate is not meant for a TLS server" };
	return e >= 0 && e <= X509_BAD_USAGE ? msg[e] : "unknown error";
}

static int b64(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	return c == '+' ? 62 : c == '/' ? 63 : -1;
}

int x509_store_add_pem(struct x509_store *s, const char *pem, size_t len)
{
	static const char begin[] = "-----BEGIN CERTIFICATE-----", end[] = "-----END CERTIFICATE-----";
	const char *p = pem, *stop = pem + len;
	int added = 0;
	while (p < stop) {
		const char *b = NULL, *e = NULL, *q;
		unsigned char *der;
		size_t n = 0;
		unsigned acc = 0;
		int bits = 0;
		for (q = p; q + sizeof begin - 1 <= stop; q++)
			if (!memcmp(q, begin, sizeof begin - 1)) {
				b = q + sizeof begin - 1;
				break;
			}
		if (!b)
			break;
		for (q = b; q + sizeof end - 1 <= stop; q++)
			if (!memcmp(q, end, sizeof end - 1)) {
				e = q;
				break;
			}
		if (!e)
			break;
		p = e + sizeof end - 1;
		der = malloc((e - b) * 3 / 4 + 3);
		if (!der)
			return -1;
		for (q = b; q < e; q++) {
			int v = b64((unsigned char)*q);
			if (v < 0)
				continue;
			acc = acc << 6 | v;
			bits += 6;
			if (bits >= 8) {
				bits -= 8;
				der[n++] = acc >> bits;
			}
		}
		{
			struct x509 *nc = realloc(s->certs, (s->n + 1) * sizeof *nc);
			unsigned char **nb;
			if (!nc) {
				free(der);
				return -1;
			}
			s->certs = nc;
			nb = realloc(s->bufs, (s->n + 1) * sizeof *nb);
			if (!nb) {
				free(der);
				return -1;
			}
			s->bufs = nb;
		}
		if (x509_parse(&s->certs[s->n], der, n)) {
			free(der);
			continue;
		}
		s->bufs[s->n++] = der;
		added++;
	}
	return added;
}

int x509_store_load(struct x509_store *s, const char *file)
{
	int fd = open(file, O_RDONLY | O_CLOEXEC), r;
	char *buf = NULL;
	size_t len = 0, cap = 0;
	ssize_t k;
	if (fd < 0)
		return -1;
	for (;;) {
		if (len == cap) {
			char *nb = realloc(buf, cap = cap ? 2 * cap : 65536);
			if (!nb) {
				free(buf);
				close(fd);
				return -1;
			}
			buf = nb;
		}
		k = read(fd, buf + len, cap - len);
		if (k <= 0)
			break;
		len += k;
	}
	close(fd);
	r = k < 0 ? -1 : x509_store_add_pem(s, buf, len);
	free(buf);
	return r;
}

void x509_store_free(struct x509_store *s)
{
	int i;
	for (i = 0; i < s->n; i++)
		free(s->bufs[i]);
	free(s->bufs);
	free(s->certs);
	memset(s, 0, sizeof *s);
}
