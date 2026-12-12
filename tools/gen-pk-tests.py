import os, subprocess, sys, tempfile

d = tempfile.mkdtemp()
msg = b"Bishop OS signature test message\n" * 3
open(os.path.join(d, "m"), "wb").write(msg)


def ssl(*a):
    return subprocess.run(["openssl", *a], capture_output=True, check=True).stdout


def carr(b):
    return "{" + ",".join(str(x) for x in b) + "}"


cases = []
for bits in (2048, 3072, 4096):
    k = os.path.join(d, "r%d" % bits)
    ssl("genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:%d" % bits, "-out", k)
    n = bytes.fromhex(ssl("rsa", "-in", k, "-noout", "-modulus").decode().split("=")[1].strip())
    for h in ("sha256", "sha384", "sha512"):
        for pss in (0, 1):
            opts = ["-sigopt", "rsa_padding_mode:pss", "-sigopt", "rsa_pss_saltlen:digest"] if pss else []
            sig = ssl("dgst", "-" + h, "-sign", k, *opts, os.path.join(d, "m"))
            cases.append(("rsa", n, pss, h, sig))
for curve, h in (("P-256", "sha256"), ("P-384", "sha384"), ("P-256", "sha512"), ("P-384", "sha256")):
    k = os.path.join(d, "e" + curve + h)
    ssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:" + curve, "-out", k)
    pub = ssl("pkey", "-in", k, "-pubout", "-outform", "DER")[-(65 if curve == "P-256" else 97):]
    for _ in range(3):
        sig = ssl("dgst", "-" + h, "-sign", k, os.path.join(d, "m"))
        cases.append(("ec", pub, 0 if curve == "P-256" else 1, h, sig))

out = ['#include <hash.h>', '#include <pk.h>', '#include <stdio.h>', '#include <string.h>', '',
       'static const unsigned char msg[] = ' + carr(msg) + ';', '']
for i, c in enumerate(cases):
    out.append("static const unsigned char k%d[] = %s, s%d[] = %s;" % (i, carr(c[1]), i, carr(c[4])))
out += ['', 'static int alg(const char *h)', '{', '\treturn h[3] == \'2\' ? HASH_SHA256 : h[3] == \'3\' ? HASH_SHA384 : HASH_SHA512;', '}', '',
        'static int check(int rsa, const unsigned char *k, size_t kl, int mode, const char *h, unsigned char *s, size_t sl)',
        '{', '\tunsigned char d[HASH_MAX];', '\tstatic const unsigned char e[] = { 1, 0, 1 };', '\thash_once(alg(h), msg, sizeof msg, d);',
        '\treturn rsa ? rsa_verify(k, kl, e, 3, mode, alg(h), d, s, sl) : ecdsa_verify(mode, k, kl, d, hash_size(alg(h)), s, sl);', '}', '',
        'int main(void)', '{', '\tunsigned char s[600];', '\tint r[4];']
for i, c in enumerate(cases):
    rsa = 1 if c[0] == "rsa" else 0
    out += ['\tmemcpy(s, s%d, sizeof s%d);' % (i, i),
            '\tr[0] = check(%d, k%d, sizeof k%d, %d, "%s", s, sizeof s%d);' % (rsa, i, i, c[2], c[3], i),
            '\ts[sizeof s%d - 5] ^= 1;' % i,
            '\tr[1] = check(%d, k%d, sizeof k%d, %d, "%s", s, sizeof s%d);' % (rsa, i, i, c[2], c[3], i),
            '\ts[sizeof s%d - 5] ^= 1;' % i,
            '\tr[2] = check(%d, k%d, sizeof k%d, %d, "%s", s, sizeof s%d);' % (rsa, i, i, 1 - c[2], "sha512" if c[3] != "sha512" else "sha256", i),
            '\tr[3] = check(%d, k%d, sizeof k%d, %d, "%s", s, sizeof s%d - 1);' % (rsa, i, i, c[2], c[3], i),
            '\tprintf("%s %d %s %%d %%d %%d %%d\\n", r[0], r[1], r[2], r[3]);' % (c[0], len(c[1]) * 8 if rsa else len(c[1]), c[3])]
out += ['\treturn 0;', '}']
open(sys.argv[1], "w").write("\n".join(out) + "\n")
exp = []
for c in cases:
    exp.append("%s %d %s 0 -1 -1 -1" % (c[0], len(c[1]) * 8 if c[0] == "rsa" else len(c[1]), c[3]))
open(sys.argv[2], "w").write("\n".join(exp) + "\n")
