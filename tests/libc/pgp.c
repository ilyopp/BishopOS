#include <fcntl.h>
#include <hash.h>
#include <pgp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned char *slurp(const char *name, size_t *len)
{
	char path[512];
	unsigned char *buf = malloc(1 << 20);
	int fd;
	ssize_t r;
	snprintf(path, sizeof path, "%s/pgp/%s", getenv("TESTDATA"), name);
	fd = open(path, O_RDONLY);
	if (fd < 0 || !buf) {
		printf("cannot open %s\n", name);
		exit(1);
	}
	r = read(fd, buf, 1 << 20);
	close(fd);
	*len = r < 0 ? 0 : r;
	return buf;
}

static void load(struct pgp_keyring *kr, const char *name)
{
	size_t len;
	unsigned char *b = slurp(name, &len);
	printf("load %-12s %d\n", name, pgp_keyring_load(kr, b, len));
	free(b);
}

static void verify(const char *what, const struct pgp_keyring *kr, const unsigned char *data, size_t dlen,
		   const char *signame)
{
	size_t slen;
	unsigned char *sig = slurp(signame, &slen);
	printf("%-28s %s\n", what, pgp_verify(kr, data, dlen, sig, slen) ? "bad" : "good");
	free(sig);
}

int main(void)
{
	struct pgp_keyring kr = { 0 }, rsa = { 0 }, ed = { 0 };
	size_t dlen, clen, tlen, i;
	unsigned char *data = slurp("data", &dlen), *clear, fpr[20], d[20];
	char *text, *hex;
	static const char abc[] = "abc";
	hash_once(HASH_SHA1, abc, 3, d);
	printf("sha1 abc ");
	for (i = 0; i < 20; i++)
		printf("%02x", d[i]);
	printf("\n");
	load(&kr, "both.asc");
	load(&kr, "old.gpg");
	load(&rsa, "rsa.asc");
	load(&ed, "ed.gpg");
	verify("rsa detached", &kr, data, dlen, "rsa.sig");
	verify("ed subkey armored", &kr, data, dlen, "ed.asc");
	verify("revoked subkey", &kr, data, dlen, "revoked.sig");
	verify("sha1 signature", &kr, data, dlen, "sha1.sig");
	verify("expired key, old signature", &kr, data, dlen, "old-valid.sig");
	verify("rsa sig, only ed keys", &ed, data, dlen, "rsa.sig");
	verify("ed sig, only rsa key", &rsa, data, dlen, "ed.asc");
	data[0] ^= 1;
	verify("signature from the future", &kr, data, dlen, "future.sig");
	verify("tampered data", &kr, data, dlen, "rsa.sig");
	data[0] ^= 1;
	verify("signature as data", &kr, data, dlen - 1, "rsa.sig");
	clear = slurp("big.asc", &clen);
	if (!pgp_verify_clear(&kr, (char *)clear, clen, &text, &tlen)) {
		printf("big clear good, %zu bytes, ends with:\n%s", tlen, text + tlen - 50);
		free(text);
	} else
		printf("big clear bad\n");
	free(clear);
	clear = slurp("clear.asc", &clen);
	if (!pgp_verify_clear(&kr, (char *)clear, clen, &text, &tlen)) {
		printf("clear good, %zu bytes:\n%s", tlen, text);
		free(text);
	} else
		printf("clear bad\n");
	for (i = 0; i < clen; i++)
		if (!memcmp(clear + i, "Bishop", 6)) {
			clear[i] = 'b';
			break;
		}
	printf("clear tampered %s\n", pgp_verify_clear(&kr, (char *)clear, clen, &text, &tlen) ? "bad" : "good");
	clear[i] = 'B';
	clear[clen - 1] = 'x';
	printf("clear trailing junk %s\n", pgp_verify_clear(&kr, (char *)clear, clen, &text, &tlen) ? "bad" : "good");
	free(clear);
	hex = (char *)slurp("rsa.fpr", &tlen);
	for (i = 0; i < 20; i++) {
		char byte[3] = { hex[2 * i], hex[2 * i + 1], 0 };
		fpr[i] = strtoul(byte, NULL, 16);
	}
	printf("revoke rsa %d\n", pgp_keyring_revoke(&kr, fpr));
	verify("rsa after revoke list", &kr, data, dlen, "rsa.sig");
	verify("ed after rsa revoked", &kr, data, dlen, "ed.asc");
	pgp_keyring_free(&kr);
	pgp_keyring_free(&rsa);
	pgp_keyring_free(&ed);
	free(data);
	free(hex);
	return 0;
}
