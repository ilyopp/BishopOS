#ifndef _PGP_H
#define _PGP_H

#include <stddef.h>
#include <stdint.h>

struct pgp_key {
	unsigned char fpr[20];
	int alg, usable, revoked, checked;
	long primary;
	uint32_t created, expires, sig_time;
	const unsigned char *body;
	unsigned char *block;
	size_t blen, blocklen;
	const unsigned char *n, *e;
	size_t nlen, elen;
	unsigned char ed[32];
};

struct pgp_keyring {
	struct pgp_key *k;
	size_t n, cap;
};

int pgp_keyring_load(struct pgp_keyring *, const void *, size_t);
int pgp_keyring_revoke(struct pgp_keyring *, const unsigned char fpr[20]);
void pgp_keyring_free(struct pgp_keyring *);
int pgp_verify(struct pgp_keyring *, const void *data, size_t len, const void *sig, size_t siglen);
int pgp_verify_clear(struct pgp_keyring *, const char *msg, size_t len, char **text, size_t *textlen);
size_t pgp_dearmor(const char *in, size_t len, unsigned char **out);

#endif
