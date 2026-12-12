# Cryptography and TLS

Everything is in libc, one file per algorithm, so a program only carries what it uses. There is no
outside library.

| Header | Provides |
|--------|----------|
| `sha1.h`, `sha256.h`, `sha512.h`, `hash.h` | SHA-1, SHA-256/384/512, HMAC, HKDF, constant-time compare, `wipe` |
| `aead.h` | AES-128/256-GCM and ChaCha20-Poly1305 |
| `curve25519.h` | X25519 key exchange, Ed25519 keys, signing and verification |
| `pk.h` | RSA (PKCS#1 v1.5 and PSS) and ECDSA P-256/P-384 verification |
| `x509.h` | Certificates, PEM bundles, chain and host name checks |
| `tls.h` | TLS 1.3 client |
| `pgp.h` | OpenPGP keyrings, detached and clearsigned signatures |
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

## OpenPGP

Debian signs its repository indexes and Arch signs each package with OpenPGP. `pgp.h` reads version 4
keys and signatures, binary or armored:

- RSA, Ed25519 (the older EdDSA form and the RFC 9580 one); other key types are ignored.
- Subkeys count only with a valid binding signature from their primary key that allows signing;
  a primary key whose self-signature forbids signing is not used either.
- Revoked keys are refused, and so is a revocation that cannot be checked. A key must be valid both
  when the signature was made and now; signatures dated more than a day ahead are refused.
- Only SHA-256/384/512 are accepted, for data and for self-signatures.
- An unknown critical subpacket makes a signature invalid.
- `pgp_verify_clear` returns only the signed text of a clearsigned message, without the trailing
  spaces the signature does not cover, and refuses anything before or after the signature block.
- `pgp_keyring_revoke` drops a key by fingerprint (Arch ships such a list).

Keys are checked lazily: their self-signatures are verified the first time a signature names them,
so loading Arch's 492 keys takes a few milliseconds.

SHA-1 exists because Alpine still signs its indexes with RSA-SHA1 and names packages by the SHA-1
of their control part.

## Tests

`tests/libc/` checks each algorithm against openssl and the RFC vectors (`tools/gen-pk-tests.py` and
`tools/gen-x509-fixtures.sh` and `tools/gen-pgp-fixtures.sh` regenerate the inputs). The TLS client was tested against openssl's server
for each cipher suite and key type, and against public servers.
