#include <curve25519.h>
#include <hash.h>
#include <pgp.h>
#include <pk.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct pkt {
	int tag;
	const unsigned char *p;
	size_t len;
};

struct sig {
	int type, pkalg, halg, has_created, has_key_expiry, has_flags, flags;
	const unsigned char *hashed, *issuer_fpr, *issuer_id, *m1, *m2, *embedded;
	size_t hlen, l1, l2, elen;
	unsigned char left[2];
	uint32_t created, key_expiry, sig_expiry;
};

static const unsigned char ed_oid[] = { 0x2b, 0x06, 0x01, 0x04, 0x01, 0xda, 0x47, 0x0f, 0x01 };

static uint32_t be32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int next_packet(const unsigned char **pp, const unsigned char *end, struct pkt *k)
{
	const unsigned char *p = *pp;
	size_t len, i, nb;
	if (p >= end || !(*p & 0x80))
		return -1;
	if (*p & 0x40) {
		k->tag = *p++ & 0x3f;
		if (p >= end)
			return -1;
		if (*p < 192)
			len = *p++;
		else if (*p < 224) {
			if (end - p < 2)
				return -1;
			len = ((size_t)(p[0] - 192) << 8) + p[1] + 192;
			p += 2;
		} else if (*p == 255) {
			if (end - p < 5)
				return -1;
			len = be32(p + 1);
			p += 5;
		} else
			return -1;
	} else {
		int lt = *p & 3;
		k->tag = *p++ >> 2 & 0xf;
		if (lt == 3)
			len = end - p;
		else {
			nb = lt == 0 ? 1 : lt == 1 ? 2 : 4;
			if ((size_t)(end - p) < nb)
				return -1;
			for (len = 0, i = 0; i < nb; i++)
				len = len << 8 | *p++;
		}
	}
	if (len > (size_t)(end - p))
		return -1;
	k->p = p;
	k->len = len;
	*pp = p + len;
	return 0;
}

static int mpi(const unsigned char **p, const unsigned char *end, const unsigned char **v, size_t *len)
{
	size_t n;
	if (end - *p < 2)
		return -1;
	n = (((size_t)(*p)[0] << 8 | (*p)[1]) + 7) / 8;
	if ((size_t)(end - *p - 2) < n)
		return -1;
	*v = *p + 2;
	*len = n;
	*p += 2 + n;
	return 0;
}

static int hash_alg(int a)
{
	return a == 8 ? HASH_SHA256 : a == 9 ? HASH_SHA384 : a == 10 ? HASH_SHA512 : a == 2 ? HASH_SHA1 : -1;
}

static int ignorable(int t)
{
	static const unsigned char ok[] = { 2, 3, 4, 7, 9, 11, 16, 21, 22, 23, 25, 27, 30, 32, 33, 34 };
	size_t i;
	for (i = 0; i < sizeof ok; i++)
		if (ok[i] == t)
			return 1;
	return 0;
}

static int subpackets(const unsigned char *p, size_t len, struct sig *s, int hashed)
{
	const unsigned char *end = p + len, *d;
	size_t n, dl;
	int t;
	while (p < end) {
		if (*p < 192)
			n = *p++;
		else if (*p < 255) {
			if (end - p < 2)
				return -1;
			n = ((size_t)(p[0] - 192) << 8) + p[1] + 192;
			p += 2;
		} else {
			if (end - p < 5)
				return -1;
			n = be32(p + 1);
			p += 5;
		}
		if (!n || n > (size_t)(end - p))
			return -1;
		t = p[0] & 0x7f;
		d = p + 1;
		dl = n - 1;
		if (t == 16 && dl == 8)
			s->issuer_id = d;
		else if (t == 33 && dl == 21 && d[0] == 4)
			s->issuer_fpr = d + 1;
		else if (hashed && t == 2 && dl == 4)
			s->created = be32(d), s->has_created = 1;
		else if (hashed && t == 3 && dl == 4)
			s->sig_expiry = be32(d);
		else if (hashed && t == 9 && dl == 4)
			s->key_expiry = be32(d), s->has_key_expiry = 1;
		else if (hashed && t == 27 && dl >= 1)
			s->flags = d[0], s->has_flags = 1;
		else if (t == 32 && (hashed || !s->embedded))
			s->embedded = d, s->elen = dl;
		else if (hashed && (p[0] & 0x80) && !ignorable(t))
			return -1;
		p += n;
	}
	return 0;
}

static int parse_sig(const unsigned char *p, size_t len, struct sig *s)
{
	const unsigned char *end = p + len, *q;
	size_t hl, ul;
	memset(s, 0, sizeof *s);
	if (len < 6 || p[0] != 4)
		return -1;
	s->type = p[1];
	s->pkalg = p[2];
	s->halg = p[3];
	hl = (size_t)p[4] << 8 | p[5];
	if (len < 6 + hl + 2)
		return -1;
	s->hashed = p;
	s->hlen = 6 + hl;
	if (subpackets(p + 6, hl, s, 1))
		return -1;
	q = p + 6 + hl;
	ul = (size_t)q[0] << 8 | q[1];
	q += 2;
	if ((size_t)(end - q) < ul + 2 || subpackets(q, ul, s, 0))
		return -1;
	q += ul;
	s->left[0] = q[0];
	s->left[1] = q[1];
	q += 2;
	if (s->pkalg == 1 || s->pkalg == 3) {
		if (mpi(&q, end, &s->m1, &s->l1))
			return -1;
	} else if (s->pkalg == 22) {
		if (mpi(&q, end, &s->m1, &s->l1) || mpi(&q, end, &s->m2, &s->l2) || s->l1 > 32 || s->l2 > 32)
			return -1;
	} else if (s->pkalg == 27) {
		if (end - q < 64)
			return -1;
		s->m1 = q;
		s->l1 = 64;
		q += 64;
	} else
		return -1;
	return q == end ? 0 : -1;
}

static int add_key(struct pgp_keyring *kr, const unsigned char *body, size_t len, long primary)
{
	struct pgp_key *k;
	const unsigned char *p, *end, *v;
	unsigned char hdr[3] = { 0x99, len >> 8, len };
	struct hash h;
	size_t vl;
	if (kr->n == kr->cap) {
		size_t c = kr->cap ? 2 * kr->cap : 16;
		void *q = realloc(kr->k, c * sizeof *kr->k);
		if (!q)
			return -1;
		kr->k = q;
		kr->cap = c;
	}
	k = &kr->k[kr->n++];
	memset(k, 0, sizeof *k);
	k->primary = primary;
	k->body = body;
	k->blen = len;
	if (len < 6 || len > 0xffff || body[0] != 4)
		return 0;
	hash_init(&h, HASH_SHA1);
	hash_update(&h, hdr, 3);
	hash_update(&h, body, len);
	hash_final(&h, k->fpr);
	k->created = be32(body + 1);
	p = body + 6;
	end = body + len;
	if (body[5] == 1 || body[5] == 3) {
		if (mpi(&p, end, &k->n, &k->nlen) || mpi(&p, end, &k->e, &k->elen))
			return 0;
		k->alg = 1;
	} else if (body[5] == 22) {
		if (end - p < 10 || p[0] != sizeof ed_oid || memcmp(p + 1, ed_oid, sizeof ed_oid))
			return 0;
		p += 10;
		if (mpi(&p, end, &v, &vl) || vl != 33 || v[0] != 0x40)
			return 0;
		memcpy(k->ed, v + 1, 32);
		k->alg = 22;
	} else if (body[5] == 27) {
		if (end - p != 32)
			return 0;
		memcpy(k->ed, p, 32);
		k->alg = 27;
	}
	k->usable = primary < 0;
	return 0;
}

static void key_hash(struct hash *h, const struct pgp_key *k)
{
	unsigned char hdr[3] = { 0x99, k->blen >> 8, k->blen };
	hash_update(h, hdr, 3);
	hash_update(h, k->body, k->blen);
}

static void finish(struct hash *h, const struct sig *s, unsigned char *d)
{
	unsigned char t[6] = { 4, 0xff, s->hlen >> 24, s->hlen >> 16, s->hlen >> 8, s->hlen };
	hash_update(h, s->hashed, s->hlen);
	hash_update(h, t, 6);
	hash_final(h, d);
}

static int matches(const struct pgp_key *k, const struct sig *s)
{
	if (s->issuer_fpr)
		return !memcmp(k->fpr, s->issuer_fpr, 20);
	if (s->issuer_id)
		return !memcmp(k->fpr + 12, s->issuer_id, 8);
	return 1;
}

static int check(const struct pgp_key *k, const struct sig *s, const unsigned char *d)
{
	unsigned char es[64];
	unsigned char *pad;
	int r, ha = hash_alg(s->halg);
	if (d[0] != s->left[0] || d[1] != s->left[1])
		return -1;
	if (k->alg == 1 && (s->pkalg == 1 || s->pkalg == 3)) {
		if (s->l1 > k->nlen || !(pad = calloc(1, k->nlen)))
			return -1;
		memcpy(pad + k->nlen - s->l1, s->m1, s->l1);
		r = rsa_verify(k->n, k->nlen, k->e, k->elen, 0, ha, d, pad, k->nlen);
		free(pad);
		return r;
	}
	if (k->alg == 22 && s->pkalg == 22) {
		memset(es, 0, 64);
		memcpy(es + 32 - s->l1, s->m1, s->l1);
		memcpy(es + 64 - s->l2, s->m2, s->l2);
		return ed25519_verify(es, d, hash_size(ha), k->ed);
	}
	if (k->alg == 27 && s->pkalg == 27)
		return ed25519_verify(s->m1, d, hash_size(ha), k->ed);
	return -1;
}

static int old_enough(const struct sig *s)
{
	return s->has_created && s->created < 1547856000;
}

static int back_signed(const struct pgp_key *pk, const struct pgp_key *sk, const struct sig *s)
{
	struct sig b;
	struct hash h;
	unsigned char d[HASH_MAX];
	int ha;
	if (!s->embedded || parse_sig(s->embedded, s->elen, &b) || b.type != 0x19)
		return 0;
	ha = hash_alg(b.halg);
	if (ha < 0 || (ha == HASH_SHA1 && !old_enough(&b)))
		return 0;
	hash_init(&h, ha);
	key_hash(&h, pk);
	key_hash(&h, sk);
	finish(&h, &b, d);
	return !check(sk, &b, d);
}

static void self_sig(struct pgp_keyring *kr, long primary, long sub, const unsigned char *uid, size_t uidlen,
		     const struct sig *s)
{
	struct pgp_key *pk = &kr->k[primary], *sk = sub >= 0 ? &kr->k[sub] : NULL;
	unsigned char d[HASH_MAX], hdr[5];
	struct hash h;
	int ha = hash_alg(s->halg);
	if (!matches(pk, s))
		return;
	if (ha < 0 || (ha == HASH_SHA1 && !old_enough(s))) {
		if (s->type == 0x20 && !sk)
			pk->revoked = 1;
		else if (s->type == 0x28 && sk)
			sk->revoked = 1;
		return;
	}
	hash_init(&h, ha);
	key_hash(&h, pk);
	if (s->type >= 0x10 && s->type <= 0x13) {
		if (!uid || sk)
			return;
		hdr[0] = 0xb4;
		hdr[1] = uidlen >> 24, hdr[2] = uidlen >> 16, hdr[3] = uidlen >> 8, hdr[4] = uidlen;
		hash_update(&h, hdr, 5);
		hash_update(&h, uid, uidlen);
	} else if (s->type == 0x18 || s->type == 0x28) {
		if (!sk)
			return;
		key_hash(&h, sk);
	} else if ((s->type != 0x1f && s->type != 0x20) || sk)
		return;
	finish(&h, s, d);
	if (check(pk, s, d))
		return;
	if (s->type == 0x20)
		pk->revoked = 1;
	else if (s->type == 0x28)
		sk->revoked = 1;
	else if (s->type == 0x18) {
		if (s->created >= sk->sig_time) {
			sk->sig_time = s->created;
			sk->expires = s->has_key_expiry ? s->key_expiry : 0;
			sk->usable = s->has_flags && (s->flags & 2) && back_signed(pk, sk, s);
		}
	} else if (s->created >= pk->sig_time) {
		pk->sig_time = s->created;
		pk->expires = s->has_key_expiry ? s->key_expiry : 0;
		pk->usable = !s->has_flags || (s->flags & 2);
	}
}

static void check_block(struct pgp_keyring *kr, long primary)
{
	struct pgp_key *pk = &kr->k[primary];
	const unsigned char *p = pk->block, *end = p + pk->blocklen, *uid = NULL;
	size_t uidlen = 0;
	long sub = -1, nsub = 0;
	struct pkt k;
	struct sig s;
	if (pk->checked)
		return;
	pk->checked = 1;
	while (p < end && !next_packet(&p, end, &k)) {
		if (k.tag == 14)
			sub = primary + ++nsub;
		else if (k.tag == 13)
			uid = k.p, uidlen = k.len;
		else if (k.tag == 17)
			uid = NULL;
		else if (k.tag == 2 && !parse_sig(k.p, k.len, &s))
			self_sig(kr, primary, sub, uid, uidlen, &s);
		else if (k.tag == 2 && k.len >= 3) {
			int type = k.p[0] == 3 ? k.p[2] : k.p[1];
			if (type == 0x20 && sub < 0)
				pk->revoked = 1;
			else if (type == 0x28 && sub >= 0)
				kr->k[sub].revoked = 1;
		}
	}
}

static int add_block(struct pgp_keyring *kr, const unsigned char *start, const unsigned char *end)
{
	unsigned char *block = malloc(end - start), *p;
	long primary = kr->n;
	struct pkt k;
	if (!block)
		return -1;
	memcpy(block, start, end - start);
	for (p = block; p < block + (end - start);) {
		if (next_packet((const unsigned char **)&p, block + (end - start), &k))
			break;
		if ((k.tag == 6 && kr->n == (size_t)primary) || k.tag == 14) {
			if (add_key(kr, k.p, k.len, k.tag == 6 ? -1 : primary)) {
				kr->n = primary;
				free(block);
				return -1;
			}
		}
	}
	kr->k[primary].block = block;
	kr->k[primary].blocklen = end - start;
	return 0;
}

int pgp_keyring_load(struct pgp_keyring *kr, const void *data, size_t len)
{
	unsigned char *bin = NULL;
	const unsigned char *p = data, *end, *start = NULL, *at;
	size_t before = kr->n;
	struct pkt k;
	int err = 0;
	if (len && !(p[0] & 0x80)) {
		len = pgp_dearmor(data, len, &bin);
		if (!len)
			return -1;
		p = bin;
	}
	end = p + len;
	while (p < end && !err) {
		at = p;
		if (next_packet(&p, end, &k)) {
			err = 1;
			p = at;
			break;
		}
		if (k.tag == 6) {
			if (start && add_block(kr, start, at))
				err = 1;
			start = at;
		}
	}
	if (start && !err && add_block(kr, start, p))
		err = 1;
	free(bin);
	return err && kr->n == before ? -1 : (int)(kr->n - before);
}

int pgp_keyring_revoke(struct pgp_keyring *kr, const unsigned char fpr[20])
{
	size_t i;
	int found = -1;
	for (i = 0; i < kr->n; i++)
		if (!memcmp(kr->k[i].fpr, fpr, 20))
			kr->k[i].revoked = 1, found = 0;
	return found;
}

void pgp_keyring_free(struct pgp_keyring *kr)
{
	size_t i;
	for (i = 0; i < kr->n; i++)
		free(kr->k[i].block);
	free(kr->k);
	memset(kr, 0, sizeof *kr);
}

static int key_ok(struct pgp_keyring *kr, const struct pgp_key *k, uint64_t t)
{
	const struct pgp_key *pk = k->primary >= 0 ? &kr->k[k->primary] : k;
	check_block(kr, k->primary >= 0 ? k->primary : k - kr->k);
	if (!k->usable || !k->alg || k->revoked || pk->revoked || t < k->created)
		return 0;
	if (k->expires && t >= (uint64_t)k->created + k->expires)
		return 0;
	return !pk->expires || t < (uint64_t)pk->created + pk->expires;
}

static int verify_any(struct pgp_keyring *kr, const void *data, size_t len, const void *sig, size_t siglen,
		      int type)
{
	unsigned char *bin = NULL, d[HASH_MAX];
	const unsigned char *p = sig, *end;
	uint64_t now = (uint64_t)time(NULL);
	struct pkt k;
	struct sig s;
	struct hash h, h2;
	size_t i;
	int ok = -1, ha;
	if (siglen && !(p[0] & 0x80)) {
		siglen = pgp_dearmor(sig, siglen, &bin);
		if (!siglen)
			return -1;
		p = bin;
	}
	end = p + siglen;
	while (ok && p < end && !next_packet(&p, end, &k)) {
		if (k.tag != 2 || parse_sig(k.p, k.len, &s) || s.type != type || !s.has_created)
			continue;
		ha = hash_alg(s.halg);
		if (ha < 0 || ha == HASH_SHA1 || (s.sig_expiry && now >= (uint64_t)s.created + s.sig_expiry) ||
		    s.created > now + 86400)
			continue;
		hash_init(&h, ha);
		hash_update(&h, data, len);
		for (i = 0; ok && i < kr->n; i++) {
			if (!matches(&kr->k[i], &s) || !key_ok(kr, &kr->k[i], s.created) || !key_ok(kr, &kr->k[i], now))
				continue;
			h2 = h;
			finish(&h2, &s, d);
			ok = check(&kr->k[i], &s, d);
		}
		wipe(&h, sizeof h);
	}
	free(bin);
	return ok;
}

int pgp_verify(struct pgp_keyring *kr, const void *data, size_t len, const void *sig, size_t siglen)
{
	return verify_any(kr, data, len, sig, siglen, 0);
}

static const char *line_end(const char *p, const char *end, size_t *len)
{
	const char *e = memchr(p, '\n', end - p);
	if (!e)
		return NULL;
	*len = e - p;
	if (*len && p[*len - 1] == '\r')
		(*len)--;
	return e + 1;
}

int pgp_verify_clear(struct pgp_keyring *kr, const char *msg, size_t len, char **text, size_t *textlen)
{
	static const char begin[] = "-----BEGIN PGP SIGNED MESSAGE-----", sigbeg[] = "-----BEGIN PGP SIGNATURE-----",
			  sigend[] = "-----END PGP SIGNATURE-----";
	const char *p = msg, *end = msg + len, *line, *next, *sigstart = NULL;
	char *out = NULL, *canon = NULL;
	size_t ll, on = 0, cn = 0, cl;
	*text = NULL;
	*textlen = 0;
	if (!(next = line_end(p, end, &ll)) || ll != sizeof begin - 1 || memcmp(p, begin, ll))
		return -1;
	for (p = next;;) {
		if (!(next = line_end(p, end, &ll)))
			return -1;
		line = p;
		p = next;
		if (!ll)
			break;
		if (ll < 6 || memcmp(line, "Hash: ", 6))
			return -1;
	}
	if (!(out = malloc(len + 1)) || !(canon = malloc(2 * len + 2)))
		goto fail;
	for (;;) {
		if (!(next = line_end(p, end, &ll)))
			goto fail;
		line = p;
		p = next;
		if (ll >= 5 && !memcmp(line, "-----", 5)) {
			if (ll != sizeof sigbeg - 1 || memcmp(line, sigbeg, ll))
				goto fail;
			sigstart = line;
			break;
		}
		if (ll >= 2 && line[0] == '-' && line[1] == ' ')
			line += 2, ll -= 2;
		for (cl = ll; cl && (line[cl - 1] == ' ' || line[cl - 1] == '\t'); cl--)
			;
		memcpy(out + on, line, cl);
		on += cl;
		out[on++] = '\n';
		if (on > cl + 1) {
			canon[cn++] = '\r';
			canon[cn++] = '\n';
		}
		memcpy(canon + cn, line, cl);
		cn += cl;
	}
	for (;;) {
		if (!(next = line_end(p, end, &ll)))
			goto fail;
		line = p;
		p = next;
		if (ll == sizeof sigend - 1 && !memcmp(line, sigend, ll))
			break;
	}
	for (; p < end; p++)
		if (*p != '\n' && *p != '\r' && *p != ' ' && *p != '\t')
			goto fail;
	if (verify_any(kr, canon, cn, sigstart, end - sigstart, 1))
		goto fail;
	free(canon);
	out[on] = 0;
	*text = out;
	*textlen = on;
	return 0;
fail:
	free(out);
	free(canon);
	return -1;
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

size_t pgp_dearmor(const char *in, size_t len, unsigned char **out)
{
	const char *p = in, *end = in + len, *line, *next;
	unsigned char *o = malloc(len ? len : 1);
	size_t n = 0, ll, i;
	unsigned acc = 0;
	int bits = 0, v, state = 0;
	*out = NULL;
	if (!o)
		return 0;
	for (; p < end; p = next) {
		if (!(next = line_end(p, end, &ll)))
			next = end, ll = end - p;
		line = p;
		if (state == 0) {
			if (ll >= 15 && !memcmp(line, "-----BEGIN PGP ", 15))
				state = 1;
			continue;
		}
		if (state == 1) {
			if (memchr(line, ':', ll))
				continue;
			state = 2;
			acc = 0, bits = 0;
			if (!ll)
				continue;
		}
		if (ll >= 13 && !memcmp(line, "-----END PGP ", 13)) {
			state = 0;
			continue;
		}
		if (state == 3 || (ll && line[0] == '=')) {
			state = 3;
			continue;
		}
		for (i = 0; i < ll; i++) {
			if (line[i] == '=') {
				while (i < ll && (line[i] == '=' || line[i] == ' ' || line[i] == '\t'))
					i++;
				if (i < ll)
					goto fail;
				break;
			}
			if (line[i] == ' ' || line[i] == '\t')
				continue;
			if ((v = b64((unsigned char)line[i])) < 0)
				goto fail;
			acc = acc << 6 | v;
			if ((bits += 6) >= 8) {
				bits -= 8;
				o[n++] = acc >> bits;
			}
		}
	}
	if (!n || state)
		goto fail;
	*out = o;
	return n;
fail:
	free(o);
	return 0;
}
