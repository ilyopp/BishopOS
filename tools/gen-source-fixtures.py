import gzip
import hashlib
import io
import lzma
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = os.path.join(root, "tests", "data", "sources")
home = tempfile.mkdtemp()


def gpg(*args, data=None):
    return subprocess.run(["gpg", "--homedir", home, "--batch", "--yes", "--quiet", "--pinentry-mode", "loopback",
                           "--passphrase", ""] + list(args), input=data, check=True, capture_output=True).stdout


def tar_bytes(files, gz=True):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for name, data in files:
            info = tarfile.TarInfo(name)
            if data is None:
                info.type = tarfile.DIRTYPE
                info.mode = 0o755
            else:
                info.size = len(data)
                info.mode = 0o644
            info.mtime = 1700000000
            t.addfile(info, io.BytesIO(data) if data is not None else None)
    raw = buf.getvalue()
    return gzip.compress(raw, mtime=0) if gz else raw


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


if os.path.isdir(out):
    shutil.rmtree(out)
os.makedirs(out)
gpg("--quick-gen-key", "Repo Test <repo@test>", "rsa3072", "sign", "never")
write(os.path.join(out, "keys", "debian", "repo.asc"), gpg("--export", "--armor", "repo@test"))

stanzas = [
    ("hello", "2.10-3", "amd64", "Depends: libgreet (>= 1.2), base-files | base-tools\n", "Friendly greeter"),
    ("libgreet", "1.4-1", "amd64", "Provides: libgreet-abi (= 1)\n", "Greeting library"),
    ("tools-doc", "1:0.9~rc1-2", "all", "Conflicts: tools-doc-old\nBreaks: hello (<< 2.0)\n", "Tool manuals"),
    ("arm-only", "1.0-1", "arm64", "", "Not for this machine"),
]
packages = ""
for name, ver, arch, extra, desc in stanzas:
    deb = ("%s %s\n" % (name, ver)).encode()
    packages += ("Package: %s\nVersion: %s\nArchitecture: %s\n%sFilename: pool/main/%s/%s_%s_%s.deb\n"
                 "Size: %d\nSHA256: %s\nDescription: %s\n long text\n .\n more\n\n"
                 % (name, ver, arch, extra, name[0], name, ver.split(":")[-1], arch, len(deb),
                    hashlib.sha256(deb).hexdigest(), desc))
pxz = lzma.compress(packages.encode(), format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64)
deb_root = os.path.join(out, "debian")
write(os.path.join(deb_root, "dists", "stable", "main", "binary-amd64", "Packages.xz"), pxz)
release = ("Origin: Test\nSuite: stable\nDate: Sat, 01 Jan 2026 00:00:00 UTC\n"
           "Valid-Until: Wed, 01 Jan 2098 00:00:00 UTC\nSHA256:\n %s %d main/binary-amd64/Packages.xz\n"
           " %s %d main/binary-amd64/Packages\n"
           % (hashlib.sha256(pxz).hexdigest(), len(pxz), hashlib.sha256(packages.encode()).hexdigest(), len(packages)))
write(os.path.join(deb_root, "dists", "stable", "InRelease"),
      gpg("-u", "repo@test", "--clearsign", data=release.encode()))
write(os.path.join(deb_root, "dists", "tampered", "InRelease"),
      gpg("-u", "repo@test", "--clearsign", data=release.replace("Suite: stable", "Suite: tampered").encode()))
write(os.path.join(deb_root, "dists", "tampered", "main", "binary-amd64", "Packages.xz"),
      lzma.compress(packages.replace("2.10-3", "9.99-1").encode(), format=lzma.FORMAT_XZ))
write(os.path.join(deb_root, "older-InRelease"), gpg("-u", "repo@test", "--clearsign", data=release.replace(
    "Date: Sat, 01 Jan 2026", "Date: Wed, 01 Jan 2025").encode()))
write(os.path.join(deb_root, "dists", "wrong", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=release.encode()))
expired = release.replace("2098", "2020").replace("Suite: stable", "Suite: old")
write(os.path.join(deb_root, "dists", "old", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=expired.encode()))
write(os.path.join(deb_root, "dists", "old", "main", "binary-amd64", "Packages.xz"), pxz)

arch_files = []
for name, ver, deps, desc in [("hello", "2.12-1", ["glibc>=2.38", "libgreet"], "Friendly greeter"),
                              ("libgreet", "1.5-2", [], "Greeting library"),
                              ("any-data", "3-1", [], "Shared data")]:
    arch = "any" if name == "any-data" else "x86_64"
    fname = "%s-%s-%s.pkg.tar.zst" % (name, ver, arch)
    desc_text = "%%FILENAME%%\n%s\n\n%%NAME%%\n%s\n\n%%VERSION%%\n%s\n\n%%DESC%%\n%s\n\n%%CSIZE%%\n10\n\n" \
                "%%SHA256SUM%%\n%s\n\n%%PGPSIG%%\nAAAA\n\n%%ARCH%%\n%s\n\n" % (
                    fname, name, ver, desc, "0" * 64, arch)
    if deps:
        desc_text += "%%DEPENDS%%\n%s\n\n" % "\n".join(deps)
    if name == "libgreet":
        desc_text += "%PROVIDES%\nlibgreet.so=1-64\n\n"
    arch_files.append(("%s-%s/" % (name, ver), None))
    arch_files.append(("%s-%s/desc" % (name, ver), desc_text.encode()))
write(os.path.join(out, "arch", "core", "os", "x86_64", "core.db"), tar_bytes(arch_files))
write(os.path.join(out, "keys", "arch", "repo.asc"), gpg("--export", "--armor", "repo@test"))

key = os.path.join(home, "apk.rsa")
subprocess.run(["openssl", "genrsa", "-out", key, "2048"], check=True, capture_output=True)
pub = subprocess.run(["openssl", "rsa", "-in", key, "-pubout"], check=True, capture_output=True).stdout
write(os.path.join(out, "keys", "alpine", "test@bishop-1.rsa.pub"), pub)
index = ("C:Q1%s\nP:hello\nV:2.12-r0\nA:x86_64\nS:100\nT:Friendly greeter\nD:so:libc.musl-x86_64.so.1 libgreet>=1.2 !hello-old\n\n"
         "C:Q1%s\nP:libgreet\nV:1.5-r1\nA:x86_64\nS:50\nT:Greeting library\np:so:libgreet.so.1=1.5\n\n" % (
             "AAAAAAAAAAAAAAAAAAAAAAAAAAA=", "BBBBBBBBBBBBBBBBBBBBBBBBBBB="))
content = tar_bytes([("DESCRIPTION", b"test"), ("APKINDEX", index.encode())])
sig = subprocess.run(["openssl", "dgst", "-sha1", "-sign", key], input=content, check=True,
                     capture_output=True).stdout
signature = tar_bytes([(".SIGN.RSA.test@bishop-1.rsa.pub", sig)])
apk_dir = os.path.join(out, "alpine", "main", "x86_64")
write(os.path.join(apk_dir, "APKINDEX.tar.gz"), signature + content)
forged = tar_bytes([("DESCRIPTION", b"test"), ("APKINDEX", index.replace("2.12-r0", "9.99-r0").encode())])
write(os.path.join(out, "alpine", "bad", "x86_64", "APKINDEX.tar.gz"), signature + forged)
subprocess.run(["gpgconf", "--homedir", home, "--kill", "all"], check=False)
shutil.rmtree(home)
print("fixtures written to", out, file=sys.stderr)
