# Cryptography and TLS

Everything is in libc, one file per algorithm, so a program only carries what it uses. There is no
outside library.

| Header | Provides |
|--------|----------|
| `sha256.h`, `sha512.h`, `hash.h` | SHA-256/384/512, HMAC, HKDF, constant-time compare, `wipe` |
| `aead.h` | AES-128/256-GCM and ChaCha20-Poly1305 |
| `curve25519.h` | X25519 key exchange, Ed25519 keys, signing and verification |
| `pk.h` | RSA (PKCS#1 v1.5 and PSS) and ECDSA P-256/P-384 verification |
| `x509.h` | Certificates, PEM bundles, chain and host name checks |
| `tls.h` | TLS 1.3 client |
| `sys/random.h` | `getrandom`, `getentropy` |

## Choices

- **Verification only** for RSA and ECDSA: nothing in the system signs with them. Ed25519 can sign, for
  package repositories.
- **TLS 1.3 only**, X25519 only. Servers that only speak TLS 1.2 are refused with a clear message.
- **Constant time** wherever a secret is involved. AES uses AES-NI when present, otherwise a version that
  computes the S-box instead of reading a table; GHASH and Poly1305 use masked integer arithmetic. With
  AES-NI the client prefers AES-GCM, without it ChaCha20-Poly1305.
- **Certificates**: the chain is checked for dates, host name (subjectAltName only, one leftmost
  wildcard, IPv4 addresses), key usage, serverAuth, CA flag, path length and signatures up to a root of
  `/etc/ssl/certs/ca-certificates.crt`. Unknown critical extensions, including name constraints, make a
  certificate unusable.
- No session resumption, no 0-RTT, no client certificates (an empty one is sent when asked).

## Trusted authorities

The `ca-certificates` package installs the bundle of the machine that builds it, or the file named by
`CA_BUNDLE`. Inside Bishop, rebuilding the package keeps the bundle already installed.

## Speed

On a recent x86-64: AES-GCM about 130 MB/s, ChaCha20-Poly1305 about 280 MB/s, an Ed25519 verification
4 ms, X25519 1.2 ms, an RSA or ECDSA verification under 1 ms.

## Tests

`tests/libc/` checks each algorithm against openssl and the RFC vectors (`tools/gen-pk-tests.py` and
`tools/gen-x509-fixtures.sh` regenerate the inputs). The TLS client was tested against openssl's server
for each cipher suite and key type, and against public servers.
