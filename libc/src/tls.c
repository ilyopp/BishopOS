#include <aead.h>
#include <arpa/inet.h>
#include <curve25519.h>
#include <errno.h>
#include <hash.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <tls.h>
#include <unistd.h>

#define REC_MAX (16384 + 256)
#define HS_MAX (256 * 1024)
#define CHAIN_MAX 16

enum { CT_CCS = 20, CT_ALERT = 21, CT_HANDSHAKE = 22, CT_APP = 23 };
enum {
	HS_CLIENT_HELLO = 1,
	HS_SERVER_HELLO = 2,
	HS_NEW_SESSION_TICKET = 4,
	HS_ENCRYPTED_EXTENSIONS = 8,
	HS_CERTIFICATE = 11,
	HS_CERTIFICATE_REQUEST = 13,
	HS_CERTIFICATE_VERIFY = 15,
	HS_FINISHED = 20,
	HS_KEY_UPDATE = 24,
};

struct dir {
	struct aead aead;
	unsigned char iv[12], secret[HASH_MAX];
	uint64_t seq;
	int on;
};

struct tls {
	int fd, failed, eof, alg, aead_type, cert_requested;
	unsigned char req_ctx[256];
	size_t hl;
	uint16_t suite;
	char err[160];
	struct dir rd, wr;
	struct hash transcript;
	unsigned char rec[5 + REC_MAX], *plain;
	size_t plen, ppos;
	unsigned char *hs;
	size_t hslen, hspos;
	int hstype;
};

static int fail(struct tls *t, const char *fmt, ...)
{
	va_list ap;
	if (!t->failed) {
		va_start(ap, fmt);
		vsnprintf(t->err, sizeof t->err, fmt, ap);
		va_end(ap);
	}
	t->failed = 1;
	return -1;
}

static int read_full(struct tls *t, unsigned char *p, size_t n)
{
	while (n) {
		ssize_t k = read(t->fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0)
			return fail(t, "read: %s", strerror(errno));
		if (k == 0)
			return fail(t, "connection closed by the server");
		p += k;
		n -= k;
	}
	return 0;
}

static int write_full(struct tls *t, const unsigned char *p, size_t n)
{
	while (n) {
		ssize_t k = write(t->fd, p, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0)
			return fail(t, "write: %s", strerror(errno));
		p += k;
		n -= k;
	}
	return 0;
}

static void nonce(const struct dir *d, unsigned char out[12])
{
	int i;
	memcpy(out, d->iv, 12);
	for (i = 0; i < 8; i++)
		out[11 - i] ^= d->seq >> (8 * i);
}

static int send_record(struct tls *t, int type, const void *data, size_t len)
{
	unsigned char buf[5 + 16384 + 1 + AEAD_TAG], n[12];
	const unsigned char *p = data;
	do {
		size_t k = len < 16384 ? len : 16384;
		if (!t->wr.on) {
			buf[0] = type, buf[1] = 3, buf[2] = 1;
			buf[3] = k >> 8, buf[4] = k;
			memcpy(buf + 5, p, k);
			if (write_full(t, buf, 5 + k))
				return -1;
		} else {
			size_t clen = k + 1 + AEAD_TAG;
			buf[0] = CT_APP, buf[1] = 3, buf[2] = 3;
			buf[3] = clen >> 8, buf[4] = clen;
			memcpy(buf + 5, p, k);
			buf[5 + k] = type;
			nonce(&t->wr, n);
			aead_seal(&t->wr.aead, n, buf, 5, buf + 5, k + 1, buf + 5);
			t->wr.seq++;
			if (write_full(t, buf, 5 + clen))
				return -1;
		}
		p += k;
		len -= k;
	} while (len);
	return 0;
}

static void send_alert(struct tls *t, int desc)
{
	unsigned char a[2] = { desc == 0 ? 1 : 2, desc };
	send_record(t, CT_ALERT, a, 2);
}

static int read_record(struct tls *t, int *type, unsigned char **data, size_t *len)
{
	size_t n;
	for (;;) {
		if (read_full(t, t->rec, 5))
			return -1;
		n = t->rec[3] << 8 | t->rec[4];
		if (n > REC_MAX || (t->rec[1] != 3))
			return fail(t, "malformed record from the server");
		if (read_full(t, t->rec + 5, n))
			return -1;
		*type = t->rec[0];
		if (*type == CT_CCS && !t->wr.on) {
			if (n != 1 || t->rec[5] != 1)
				return fail(t, "malformed change_cipher_spec");
			continue;
		}
		if (!t->rd.on) {
			if (*type != CT_HANDSHAKE && *type != CT_ALERT)
				return fail(t, "unexpected record type %d", *type);
			*data = t->rec + 5;
			*len = n;
			return 0;
		}
		if (*type != CT_APP) {
			return fail(t, "unencrypted record after the handshake");
		}
		{
			unsigned char nn[12];
			nonce(&t->rd, nn);
			if (n < AEAD_TAG + 1 || aead_open(&t->rd.aead, nn, t->rec, 5, t->rec + 5, n, t->rec + 5)) {
				send_alert(t, 20);
				return fail(t, "record failed authentication");
			}
			t->rd.seq++;
			n -= AEAD_TAG;
			while (n && !t->rec[5 + n - 1])
				n--;
			if (!n)
				return fail(t, "record without content type");
			*type = t->rec[5 + n - 1];
			*data = t->rec + 5;
			*len = n - 1;
			if (*len > 16384)
				return fail(t, "record too long");
			return 0;
		}
	}
}

static int handle_alert(struct tls *t, const unsigned char *p, size_t n)
{
	if (n != 2)
		return fail(t, "malformed alert");
	if (p[1] == 0) {
		t->eof = 1;
		return 0;
	}
	switch (p[1]) {
	case 40:
		return fail(t, "server refused the handshake (it may not support TLS 1.3)");
	case 42:
	case 43:
	case 44:
	case 45:
	case 46:
	case 48:
		return fail(t, "server rejected the certificates (alert %d)", p[1]);
	case 70:
		return fail(t, "server does not support TLS 1.3");
	case 112:
		return fail(t, "server does not know this host name");
	}
	return fail(t, "server sent alert %d", p[1]);
}

static int next_hs(struct tls *t, int *type, unsigned char **body, size_t *len)
{
	for (;;) {
		size_t avail = t->hslen - t->hspos, mlen;
		if (avail >= 4) {
			unsigned char *h = t->hs + t->hspos;
			mlen = (size_t)h[1] << 16 | h[2] << 8 | h[3];
			if (mlen > HS_MAX)
				return fail(t, "handshake message too long");
			if (avail >= 4 + mlen) {
				*type = h[0];
				*body = h + 4;
				*len = mlen;
				t->hspos += 4 + mlen;
				return 0;
			}
		}
		{
			int rt;
			unsigned char *d;
			size_t dl;
			if (read_record(t, &rt, &d, &dl))
				return -1;
			if (rt == CT_ALERT) {
				if (!handle_alert(t, d, dl))
					return fail(t, "connection closed during the handshake");
				return -1;
			}
			if (rt != CT_HANDSHAKE || !dl)
				return fail(t, "unexpected record during the handshake");
			if (t->hspos) {
				memmove(t->hs, t->hs + t->hspos, t->hslen - t->hspos);
				t->hslen -= t->hspos;
				t->hspos = 0;
			}
			if (t->hslen + dl > HS_MAX + 4)
				return fail(t, "handshake too long");
			memcpy(t->hs + t->hslen, d, dl);
			t->hslen += dl;
		}
	}
}

static void expand_label(int alg, const unsigned char *secret, const char *label, const unsigned char *ctx,
			 size_t ctxlen, unsigned char *out, size_t len)
{
	unsigned char info[2 + 1 + 255 + 1 + 64];
	size_t ll = strlen(label), n = 0;
	info[n++] = len >> 8;
	info[n++] = len;
	info[n++] = 6 + ll;
	memcpy(info + n, "tls13 ", 6);
	memcpy(info + n + 6, label, ll);
	n += 6 + ll;
	info[n++] = ctxlen;
	memcpy(info + n, ctx, ctxlen);
	n += ctxlen;
	hkdf_expand(alg, secret, info, n, out, len);
}

static void derive(struct tls *t, const unsigned char *secret, const char *label, const unsigned char *th,
		   unsigned char *out)
{
	expand_label(t->alg, secret, label, th, t->hl, out, t->hl);
}

static void snapshot(struct tls *t, unsigned char *out)
{
	struct hash copy = t->transcript;
	hash_final(&copy, out);
}

static void set_keys(struct tls *t, struct dir *d, const unsigned char *secret)
{
	unsigned char key[32];
	size_t kl = aead_keylen(t->aead_type);
	memcpy(d->secret, secret, t->hl);
	expand_label(t->alg, secret, "key", NULL, 0, key, kl);
	expand_label(t->alg, secret, "iv", NULL, 0, d->iv, 12);
	aead_init(&d->aead, t->aead_type, key);
	d->seq = 0;
	d->on = 1;
	wipe(key, sizeof key);
}

static void put16(unsigned char **p, unsigned v)
{
	*(*p)++ = v >> 8;
	*(*p)++ = v;
}

extern int __aes_ni;
int __aesni_ok(void);

static size_t client_hello(unsigned char *buf, const char *host, const unsigned char *pub)
{
	unsigned char *p = buf + 4, *ext, *mark;
	size_t hostlen = host ? strlen(host) : 0;
	int ni;
	struct in_addr ip;
	if (__aes_ni < 0)
		__aes_ni = __aesni_ok();
	ni = __aes_ni;
	put16(&p, 0x0303);
	if (getentropy(p, 32))
		return 0;
	p += 32;
	*p++ = 32;
	if (getentropy(p, 32))
		return 0;
	p += 32;
	put16(&p, 6);
	put16(&p, ni ? 0x1301 : 0x1303);
	put16(&p, 0x1302);
	put16(&p, ni ? 0x1303 : 0x1301);
	*p++ = 1;
	*p++ = 0;
	ext = p;
	p += 2;
	if (host && hostlen && hostlen < 256 && inet_pton(AF_INET, host, &ip) != 1) {
		put16(&p, 0);
		put16(&p, hostlen + 5);
		put16(&p, hostlen + 3);
		*p++ = 0;
		put16(&p, hostlen);
		memcpy(p, host, hostlen);
		p += hostlen;
	}
	put16(&p, 43);
	put16(&p, 3);
	*p++ = 2;
	put16(&p, 0x0304);
	put16(&p, 10);
	put16(&p, 4);
	put16(&p, 2);
	put16(&p, 0x001d);
	put16(&p, 51);
	put16(&p, 38);
	put16(&p, 36);
	put16(&p, 0x001d);
	put16(&p, 32);
	memcpy(p, pub, 32);
	p += 32;
	{
		static const uint16_t algs[] = { 0x0403, 0x0503, 0x0807, 0x0804, 0x0805, 0x0806, 0x0401, 0x0501, 0x0601 };
		size_t i, n = sizeof algs / sizeof *algs;
		put16(&p, 13);
		put16(&p, 2 + 2 * n);
		put16(&p, 2 * n);
		for (i = 0; i < n; i++)
			put16(&p, algs[i]);
	}
	put16(&p, 16);
	put16(&p, 11);
	put16(&p, 9);
	*p++ = 8;
	memcpy(p, "http/1.1", 8);
	p += 8;
	mark = ext;
	put16(&mark, p - ext - 2);
	buf[0] = HS_CLIENT_HELLO;
	buf[1] = (p - buf - 4) >> 16;
	buf[2] = (p - buf - 4) >> 8;
	buf[3] = p - buf - 4;
	return p - buf;
}

static const char *suite_name(uint16_t s)
{
	return s == 0x1301 ? "TLS_AES_128_GCM_SHA256" : s == 0x1302 ? "TLS_AES_256_GCM_SHA384" : "TLS_CHACHA20_POLY1305_SHA256";
}

static int server_hello(struct tls *t, const unsigned char *b, size_t n, const unsigned char *sid, unsigned char *peer)
{
	static const unsigned char hrr[32] = { 0xcf, 0x21, 0xad, 0x74, 0xe5, 0x9a, 0x61, 0x11, 0xbe, 0x1d, 0x8c,
					       0x02, 0x1e, 0x65, 0xb8, 0x91, 0xc2, 0xa2, 0x11, 0x16, 0x7a, 0xbb,
					       0x8c, 0x5e, 0x07, 0x9e, 0x09, 0xe2, 0xc8, 0xa8, 0x33, 0x9c };
	const unsigned char *end = b + n, *e, *eend;
	int version = 0, have_key = 0, have_version = 0;
	if (n < 2 + 32 + 1 + 32 + 3 + 2 || b[0] != 3 || b[1] != 3)
		return fail(t, "malformed server hello");
	if (!memcmp(b + 2, hrr, 32))
		return fail(t, "server asked for a key exchange other than X25519");
	if (b[34] != 32 || memcmp(b + 35, sid, 32))
		return fail(t, "server hello does not echo the session id");
	t->suite = b[67] << 8 | b[68];
	if (b[69] != 0)
		return fail(t, "server chose compression");
	if (t->suite == 0x1301)
		t->alg = HASH_SHA256, t->aead_type = AEAD_AES128_GCM;
	else if (t->suite == 0x1302)
		t->alg = HASH_SHA384, t->aead_type = AEAD_AES256_GCM;
	else if (t->suite == 0x1303)
		t->alg = HASH_SHA256, t->aead_type = AEAD_CHACHA20_POLY1305;
	else
		return fail(t, "server chose cipher suite %04x that was not offered", t->suite);
	t->hl = hash_size(t->alg);
	e = b + 72;
	if (b + 72 > end || (size_t)(b[70] << 8 | b[71]) != (size_t)(end - e))
		return fail(t, "malformed server hello extensions");
	for (; e < end; e = eend) {
		unsigned type, len;
		if (end - e < 4)
			return fail(t, "malformed server hello extension");
		type = e[0] << 8 | e[1];
		len = e[2] << 8 | e[3];
		e += 4;
		eend = e + len;
		if (eend > end)
			return fail(t, "malformed server hello extension");
		if (type == 43 && len == 2 && !have_version) {
			version = e[0] << 8 | e[1];
			have_version = 1;
		} else if (type == 51 && !have_key) {
			if (len != 36 || (e[0] << 8 | e[1]) != 0x001d || (e[2] << 8 | e[3]) != 32)
				return fail(t, "server key share is not X25519");
			memcpy(peer, e + 4, 32);
			have_key = 1;
		} else
			return fail(t, "unexpected extension %u in server hello", type);
	}
	if (version != 0x0304)
		return fail(t, "server does not speak TLS 1.3");
	if (!have_key)
		return fail(t, "server sent no key share");
	return 0;
}

static int check_extensions(struct tls *t, const unsigned char *b, size_t n)
{
	const unsigned char *end = b + n, *e;
	if (n < 2 || (size_t)(b[0] << 8 | b[1]) != n - 2)
		return fail(t, "malformed encrypted extensions");
	for (e = b + 2; e < end;) {
		unsigned len;
		if (end - e < 4)
			return fail(t, "malformed encrypted extensions");
		len = e[2] << 8 | e[3];
		if ((size_t)(end - e - 4) < len)
			return fail(t, "malformed encrypted extensions");
		e += 4 + len;
	}
	return 0;
}

static int read_u24(const unsigned char **p, const unsigned char *end, size_t *v)
{
	if (end - *p < 3)
		return -1;
	*v = (size_t)(*p)[0] << 16 | (*p)[1] << 8 | (*p)[2];
	*p += 3;
	return (size_t)(end - *p) < *v ? -1 : 0;
}

static int certificates(struct tls *t, const unsigned char *b, size_t n, struct x509 *chain, int *count)
{
	const unsigned char *p = b, *end = b + n, *lend;
	size_t len;
	if (n < 1 || (size_t)b[0] + 1 > n)
		return fail(t, "malformed certificate message");
	p += 1 + b[0];
	if (read_u24(&p, end, &len) || p + len != end)
		return fail(t, "malformed certificate list");
	lend = p + len;
	*count = 0;
	while (p < lend) {
		size_t cl, el;
		if (read_u24(&p, lend, &cl) || !cl)
			return fail(t, "malformed certificate entry");
		if (*count < CHAIN_MAX) {
			if (x509_parse(&chain[*count], p, cl))
				return fail(t, "cannot parse certificate %d of the server", *count + 1);
			(*count)++;
		}
		p += cl;
		if (lend - p < 2)
			return fail(t, "malformed certificate entry");
		el = p[0] << 8 | p[1];
		p += 2;
		if ((size_t)(lend - p) < el)
			return fail(t, "malformed certificate entry");
		p += el;
	}
	if (!*count)
		return fail(t, "server sent no certificate");
	return 0;
}

static int verify_signature(struct tls *t, const struct x509 *leaf, const unsigned char *b, size_t n,
			    const unsigned char *th)
{
	unsigned char msg[64 + 34 + HASH_MAX];
	unsigned scheme, len;
	if (n < 4)
		return fail(t, "malformed certificate verify");
	scheme = b[0] << 8 | b[1];
	len = b[2] << 8 | b[3];
	if (len != n - 4)
		return fail(t, "malformed certificate verify");
	if ((scheme == 0x0403 && leaf->key_type != KEY_P256) || (scheme == 0x0503 && leaf->key_type != KEY_P384) ||
	    scheme == 0x0603 || (scheme >> 8 != 8 && (scheme & 0xff) == 1))
		return fail(t, "server used signature scheme %04x", scheme);
	memset(msg, 0x20, 64);
	memcpy(msg + 64, "TLS 1.3, server CertificateVerify", 34);
	memcpy(msg + 98, th, t->hl);
	if (pubkey_verify(leaf->key_type, leaf->key, leaf->keylen, leaf->rsa_e, leaf->rsa_elen, scheme, msg, 98 + t->hl,
			  b + 4, len))
		return fail(t, "server signature does not verify");
	return 0;
}

static void add_transcript(struct tls *t, int type, const unsigned char *body, size_t len)
{
	unsigned char h[4] = { type, len >> 16, len >> 8, len };
	hash_update(&t->transcript, h, 4);
	hash_update(&t->transcript, body, len);
}

static int handshake(struct tls *t, const char *host, const struct x509_store *roots, int flags)
{
	unsigned char ch[1024], priv[32], pub[32], peer[32], shared[32], sid[32];
	unsigned char early[HASH_MAX], secret[HASH_MAX], cs[HASH_MAX], ss[HASH_MAX], th[HASH_MAX], fk[HASH_MAX],
		empty[HASH_MAX], zero[HASH_MAX] = { 0 };
	struct x509 *chain = NULL;
	unsigned char *certmsg = NULL;
	struct hash saved;
	unsigned char *body;
	size_t len, chlen;
	int type, count = 0, have_verify = 0, r = -1;
	if (getentropy(priv, 32))
		return fail(t, "no randomness available");
	x25519_base(pub, priv);
	chlen = client_hello(ch, host, pub);
	if (!chlen) {
		fail(t, "no randomness available");
		goto out;
	}
	memcpy(sid, ch + 4 + 2 + 32 + 1, 32);
	if (send_record(t, CT_HANDSHAKE, ch, chlen))
		goto out;
	if (next_hs(t, &type, &body, &len))
		goto out;
	if (type != HS_SERVER_HELLO) {
		fail(t, "expected server hello");
		goto out;
	}
	if (server_hello(t, body, len, sid, peer))
		goto out;
	hash_init(&t->transcript, t->alg);
	hash_update(&t->transcript, ch, chlen);
	add_transcript(t, type, body, len);
	if (x25519(shared, priv, peer)) {
		fail(t, "invalid server key share");
		goto out;
	}
	hkdf_extract(t->alg, NULL, 0, zero, t->hl, early);
	hash_once(t->alg, "", 0, empty);
	derive(t, early, "derived", empty, secret);
	hkdf_extract(t->alg, secret, t->hl, shared, 32, secret);
	snapshot(t, th);
	derive(t, secret, "c hs traffic", th, cs);
	derive(t, secret, "s hs traffic", th, ss);
	set_keys(t, &t->rd, ss);
	if (t->hspos != t->hslen) {
		fail(t, "handshake data left over before encryption");
		goto out;
	}
	chain = calloc(CHAIN_MAX, sizeof *chain);
	if (!chain) {
		fail(t, "out of memory");
		goto out;
	}
	if (next_hs(t, &type, &body, &len))
		goto out;
	if (type != HS_ENCRYPTED_EXTENSIONS) {
		fail(t, "expected encrypted extensions");
		goto out;
	}
	if (check_extensions(t, body, len))
		goto out;
	add_transcript(t, type, body, len);
	for (;;) {
		if (next_hs(t, &type, &body, &len))
			goto out;
		if (type == HS_CERTIFICATE_REQUEST && !count && !t->cert_requested) {
			if (!len || (size_t)body[0] + 1 > len) {
				fail(t, "malformed certificate request");
				goto out;
			}
			t->cert_requested = 1;
			memcpy(t->req_ctx, body, body[0] + 1);
			add_transcript(t, type, body, len);
			continue;
		}
		if (type == HS_CERTIFICATE && !count) {
			certmsg = malloc(len ? len : 1);
			if (!certmsg) {
				fail(t, "out of memory");
				goto out;
			}
			memcpy(certmsg, body, len);
			if (certificates(t, certmsg, len, chain, &count))
				goto out;
			if (!(flags & TLS_INSECURE)) {
				int e = x509_verify(chain, count, host, time(NULL), roots);
				if (e) {
					fail(t, "%s", x509_error(e));
					goto out;
				}
			}
			add_transcript(t, type, body, len);
			continue;
		}
		if (type == HS_CERTIFICATE_VERIFY && count && !have_verify) {
			snapshot(t, th);
			if (verify_signature(t, &chain[0], body, len, th))
				goto out;
			have_verify = 1;
			add_transcript(t, type, body, len);
			continue;
		}
		if (type == HS_FINISHED && have_verify)
			break;
		fail(t, "unexpected handshake message %d", type);
		goto out;
	}
	snapshot(t, th);
	expand_label(t->alg, ss, "finished", NULL, 0, fk, t->hl);
	hmac_once(t->alg, fk, t->hl, th, t->hl, fk);
	if (len != t->hl || !ct_equal(fk, body, len)) {
		fail(t, "server finished message does not verify");
		goto out;
	}
	if (t->hspos != t->hslen) {
		fail(t, "handshake data left over before the key change");
		goto out;
	}
	add_transcript(t, type, body, len);
	snapshot(t, th);
	saved = t->transcript;
	derive(t, secret, "derived", empty, secret);
	hkdf_extract(t->alg, secret, t->hl, zero, t->hl, secret);
	derive(t, secret, "c ap traffic", th, early);
	derive(t, secret, "s ap traffic", th, secret);
	{
		static const unsigned char ccs[] = { CT_CCS, 3, 3, 0, 1, 1 };
		unsigned char fin[4 + HASH_MAX];
		if (write_full(t, ccs, sizeof ccs))
			goto out;
		set_keys(t, &t->wr, cs);
		if (t->cert_requested) {
			unsigned char none[4 + 256 + 3];
			size_t cl = t->req_ctx[0], nl = 1 + cl + 3;
			none[0] = HS_CERTIFICATE, none[1] = 0, none[2] = nl >> 8, none[3] = nl;
			memcpy(none + 4, t->req_ctx, 1 + cl);
			memset(none + 5 + cl, 0, 3);
			hash_update(&saved, none, 4 + nl);
			if (send_record(t, CT_HANDSHAKE, none, 4 + nl))
				goto out;
		}
		hash_final(&saved, th);
		expand_label(t->alg, cs, "finished", NULL, 0, fk, t->hl);
		fin[0] = HS_FINISHED, fin[1] = 0, fin[2] = 0, fin[3] = t->hl;
		hmac_once(t->alg, fk, t->hl, th, t->hl, fin + 4);
		if (send_record(t, CT_HANDSHAKE, fin, 4 + t->hl))
			goto out;
	}
	set_keys(t, &t->wr, early);
	set_keys(t, &t->rd, secret);
	r = 0;
out:
	free(chain);
	free(certmsg);
	wipe(priv, sizeof priv);
	wipe(shared, sizeof shared);
	wipe(secret, sizeof secret);
	wipe(early, sizeof early);
	wipe(cs, sizeof cs);
	wipe(ss, sizeof ss);
	wipe(fk, sizeof fk);
	if (r)
		fail(t, "handshake failed");
	return r;
}

struct tls *tls_connect(int fd, const char *host, const struct x509_store *roots, int flags, char *err, size_t errlen)
{
	struct tls *t = calloc(1, sizeof *t);
	if (!t) {
		snprintf(err, errlen, "out of memory");
		return NULL;
	}
	t->hs = malloc(HS_MAX + 4 + REC_MAX);
	if (!t->hs) {
		free(t);
		snprintf(err, errlen, "out of memory");
		return NULL;
	}
	t->fd = fd;
	if (!(flags & TLS_INSECURE) && (!roots || !roots->n || !host || !*host)) {
		snprintf(err, errlen, !host || !*host ? "no host name to check the certificate against" : "no trusted certificate authorities");
		free(t->hs);
		free(t);
		return NULL;
	}
	if (handshake(t, host, roots, flags)) {
		snprintf(err, errlen, "%s", t->err);
		send_alert(t, 40);
		tls_close(t);
		return NULL;
	}
	return t;
}

static int post_handshake(struct tls *t, const unsigned char *d, size_t n)
{
	if (t->hslen + n > HS_MAX + 4)
		return fail(t, "handshake message too long");
	memcpy(t->hs + t->hslen, d, n);
	t->hslen += n;
	for (;;) {
		size_t avail = t->hslen - t->hspos, mlen;
		unsigned char *h = t->hs + t->hspos;
		if (avail < 4)
			break;
		mlen = (size_t)h[1] << 16 | h[2] << 8 | h[3];
		if (mlen > HS_MAX)
			return fail(t, "handshake message too long");
		if (avail < 4 + mlen)
			break;
		if (h[0] == HS_KEY_UPDATE) {
			unsigned char next[HASH_MAX];
			if (mlen != 1 || h[4] > 1)
				return fail(t, "malformed key update");
			expand_label(t->alg, t->rd.secret, "traffic upd", NULL, 0, next, t->hl);
			set_keys(t, &t->rd, next);
			if (h[4] == 1) {
				static const unsigned char ku[] = { HS_KEY_UPDATE, 0, 0, 1, 0 };
				if (send_record(t, CT_HANDSHAKE, ku, sizeof ku)) {
					wipe(next, sizeof next);
					return -1;
				}
				expand_label(t->alg, t->wr.secret, "traffic upd", NULL, 0, next, t->hl);
				set_keys(t, &t->wr, next);
			}
			wipe(next, sizeof next);
		} else if (h[0] != HS_NEW_SESSION_TICKET) {
			return fail(t, "unexpected handshake message %d after the handshake", h[0]);
		}
		t->hspos += 4 + mlen;
	}
	memmove(t->hs, t->hs + t->hspos, t->hslen - t->hspos);
	t->hslen -= t->hspos;
	t->hspos = 0;
	return 0;
}

ssize_t tls_read(struct tls *t, void *buf, size_t n)
{
	while (t->ppos == t->plen) {
		int type;
		unsigned char *d;
		size_t len;
		if (t->eof)
			return 0;
		if (t->failed)
			return -1;
		if (read_record(t, &type, &d, &len))
			return -1;
		if (type == CT_APP) {
			t->plain = d;
			t->plen = len;
			t->ppos = 0;
		} else if (type == CT_ALERT) {
			if (handle_alert(t, d, len))
				return -1;
		} else if (type == CT_HANDSHAKE) {
			if (post_handshake(t, d, len))
				return -1;
		} else {
			fail(t, "unexpected record type %d", type);
			return -1;
		}
	}
	if (n > t->plen - t->ppos)
		n = t->plen - t->ppos;
	memcpy(buf, t->plain + t->ppos, n);
	t->ppos += n;
	return n;
}

ssize_t tls_write(struct tls *t, const void *buf, size_t n)
{
	if (t->failed)
		return -1;
	if (send_record(t, CT_APP, buf, n))
		return -1;
	return n;
}

const char *tls_error(const struct tls *t)
{
	return t->failed ? t->err : "no error";
}

const char *tls_cipher(const struct tls *t)
{
	return suite_name(t->suite);
}

void tls_close(struct tls *t)
{
	if (!t)
		return;
	if (t->wr.on && !t->failed)
		send_alert(t, 0);
	{
		unsigned char *hs = t->hs;
		wipe(hs, HS_MAX + 4 + REC_MAX);
		wipe(t, sizeof *t);
		free(hs);
		free(t);
	}
}
