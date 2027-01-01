#ifndef _X509_H
#define _X509_H

#include <stddef.h>

enum { KEY_NONE, KEY_RSA, KEY_P256, KEY_P384, KEY_ED25519 };

enum {
	X509_OK,
	X509_BAD_CERT,
	X509_EXPIRED,
	X509_BAD_HOST,
	X509_UNTRUSTED,
	X509_BAD_SIGNATURE,
	X509_NOT_CA,
	X509_NO_MEMORY,
	X509_BAD_USAGE,
};

struct x509 {
	const unsigned char *der, *tbs, *sig, *issuer, *subject, *key, *rsa_e, *san;
	size_t len, tbslen, siglen, issuerlen, subjectlen, keylen, rsa_elen, sanlen;
	int sig_alg, key_type, is_ca, pathlen, key_usage, server_auth;
	long long not_before, not_after;
};

struct x509_store {
	struct x509 *certs;
	unsigned char **bufs;
	int n;
};

int x509_parse(struct x509 *, const unsigned char *der, size_t len);
int x509_public_key(struct x509 *, const unsigned char *der, size_t len);
int x509_signed_by(const struct x509 *cert, const struct x509 *issuer);
int x509_check_host(const struct x509 *, const char *host);
int x509_verify(const struct x509 *chain, int n, const char *host, long long now, const struct x509_store *roots);
const char *x509_error(int);

int x509_store_load(struct x509_store *, const char *pemfile);
int x509_store_add_pem(struct x509_store *, const char *pem, size_t len);
void x509_store_free(struct x509_store *);

int pubkey_verify(int key_type, const unsigned char *key, size_t keylen, const unsigned char *e, size_t elen, int scheme,
		  const void *msg, size_t msglen, const unsigned char *sig, size_t siglen);

enum {
	SIG_RSA_PKCS1_SHA256 = 0x0401,
	SIG_RSA_PKCS1_SHA384 = 0x0501,
	SIG_RSA_PKCS1_SHA512 = 0x0601,
	SIG_ECDSA_P256_SHA256 = 0x0403,
	SIG_ECDSA_P384_SHA384 = 0x0503,
	SIG_ECDSA_SHA512 = 0x0603,
	SIG_RSA_PSS_SHA256 = 0x0804,
	SIG_RSA_PSS_SHA384 = 0x0805,
	SIG_RSA_PSS_SHA512 = 0x0806,
	SIG_ED25519 = 0x0807,
};

#endif
