#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <x509.h>

static struct x509 load(const char *name)
{
	struct x509_store s = { 0 };
	char path[512];
	snprintf(path, sizeof path, "%s/x509/%s.pem", getenv("TESTDATA"), name);
	if (x509_store_load(&s, path) != 1) {
		printf("cannot load %s\n", name);
		exit(1);
	}
	return s.certs[0];
}

static void run(const char *label, const char *const *names, int n, const char *host, long long now,
		const struct x509_store *roots)
{
	struct x509 chain[8];
	int i;
	for (i = 0; i < n; i++)
		chain[i] = load(names[i]);
	printf("%-28s %s\n", label, x509_error(x509_verify(chain, n, host, now, roots)));
}

int main(void)
{
	struct x509_store roots = { 0 };
	char path[512];
	long long now = 1781000000, before = 1760000000, after = 1800000000;
	static const char *const ok[] = { "leaf", "inter" }, *const rev[] = { "leaf", "root-rsa", "inter" };
	static const char *const ed[] = { "leaf-ed", "inter" }, *const rsa[] = { "leaf-rsa" };
	static const char *const client[] = { "client", "inter" }, *const fake[] = { "under-fake", "fake-ca", "inter" };
	static const char *const deep[] = { "deep", "inter2", "inter" }, *const nosan[] = { "nosan", "inter" };
	static const char *const alone[] = { "leaf" };
	struct x509 c;
	snprintf(path, sizeof path, "%s/x509/root-rsa.pem", getenv("TESTDATA"));
	printf("loaded %d\n", x509_store_load(&roots, path));
	snprintf(path, sizeof path, "%s/x509/root-ed.pem", getenv("TESTDATA"));
	printf("loaded %d\n", x509_store_load(&roots, path));
	run("ok", ok, 2, "example.test", now, &roots);
	run("upper case", ok, 2, "EXAMPLE.test.", now, &roots);
	run("wildcard", ok, 2, "a.wild.test", now, &roots);
	run("wildcard two labels", ok, 2, "a.b.wild.test", now, &roots);
	run("wildcard bare", ok, 2, "wild.test", now, &roots);
	run("ip", ok, 2, "10.0.2.15", now, &roots);
	run("other ip", ok, 2, "10.0.2.16", now, &roots);
	run("wrong host", ok, 2, "example.org", now, &roots);
	run("not yet valid", ok, 2, "example.test", before, &roots);
	run("expired", ok, 2, "example.test", after, &roots);
	run("extra and unordered", rev, 3, "example.test", now, &roots);
	run("missing intermediate", alone, 1, "example.test", now, &roots);
	run("ed25519 leaf", ed, 2, "example.test", now, &roots);
	run("ed25519 root rsa leaf", rsa, 1, "example.test", now, &roots);
	run("client only", client, 2, "example.test", now, &roots);
	run("signed by non-ca", fake, 3, "example.test", now, &roots);
	run("pathlen exceeded", deep, 3, "example.test", now, &roots);
	run("no san", nosan, 2, "nosan", now, &roots);
	run("no host", ok, 2, NULL, now, &roots);
	{
		struct x509_store bad = { 0 };
		static const char *const under[] = { "under-fake" };
		snprintf(path, sizeof path, "%s/x509/fake-ca.pem", getenv("TESTDATA"));
		x509_store_load(&bad, path);
		run("non-ca root", under, 1, "example.test", now, &bad);
		x509_store_free(&bad);
	}
	c = load("leaf");
	((unsigned char *)c.tbs)[c.tbslen - 3] ^= 1;
	{
		struct x509 chain[2] = { c, load("inter") };
		printf("%-28s %s\n", "tampered", x509_error(x509_verify(chain, 2, "example.test", now, &roots)));
	}
	printf("garbage %d\n", x509_parse(&c, (const unsigned char *)"\x30\x03\x02\x01", 4));
	x509_store_free(&roots);
	return 0;
}
