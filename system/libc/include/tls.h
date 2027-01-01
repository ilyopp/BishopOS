#ifndef _TLS_H
#define _TLS_H

#include <sys/types.h>
#include <x509.h>

#define TLS_INSECURE 1

#define TLS_CA_FILE "/etc/ssl/certs/ca-certificates.crt"

struct tls;

struct tls *tls_connect(int fd, const char *host, const struct x509_store *roots, int flags, char *err, size_t errlen);
ssize_t tls_read(struct tls *, void *, size_t);
ssize_t tls_write(struct tls *, const void *, size_t);
const char *tls_error(const struct tls *);
const char *tls_cipher(const struct tls *);
void tls_close(struct tls *);

#endif
