import base64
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


def tar_bytes(files, gz=True, end=True, mtime=1700000000):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for name, data in files:
            info = tarfile.TarInfo(name)
            if data is None:
                info.type = tarfile.DIRTYPE
                info.mode = 0o755
            else:
                info.size = len(data)
                base = name.rsplit("/", 1)[-1]
                info.mode = 0o755 if base in ("preinst", "postinst", "prerm", "postrm") or \
                    base.startswith((".pre-", ".post-")) else 0o644
            info.mtime = mtime
            t.addfile(info, io.BytesIO(data) if data is not None else None)
    raw = buf.getvalue()
    if not end:
        raw = raw.rstrip(b"\0")
        raw += b"\0" * (-len(raw) % 512)
    return gzip.compress(raw, mtime=0) if gz else raw


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def ar(members):
    data = b"!<arch>\n"
    for name, body in members:
        data += ("%-16s%-12d%-6d%-6d%-8s%-10d`\n" % (name, 1700000000, 0, 0, "100644", len(body))).encode()
        data += body + (b"\n" if len(body) % 2 else b"")
    return data


def files_for(name, ver):
    return [("usr/", None), ("usr/share/", None), ("usr/share/%s/" % name, None),
            ("usr/share/%s/version" % name, ("%s %s\n" % (name, ver)).encode())]


if os.path.isdir(out):
    shutil.rmtree(out)
os.makedirs(out)
gpg("--quick-gen-key", "Repo Test <repo@test>", "rsa3072", "sign", "never")
gpg("--quick-gen-key", "Other Test <other@test>", "ed25519", "sign", "never")
write(os.path.join(out, "keys", "debian", "repo.asc"), gpg("--export", "--armor", "repo@test"))
write(os.path.join(out, "keys", "arch", "repo.asc"), gpg("--export", "--armor", "repo@test"))

deb_root = os.path.join(out, "debian")
stanzas = [
    ("hello", "2.10-3", "amd64", "Depends: libgreet (>= 1.2), greet-data | base-files\n", "Friendly greeter"),
    ("libgreet", "1.4-1", "amd64", "Provides: libgreet-abi (= 1)\n", "Greeting library"),
    ("greet-data", "1.0-1", "all", "", "Greeting words"),
    ("hello-legacy", "1.0-1", "amd64", "Conflicts: hello\n", "Old greeter"),
    ("broken", "1.0-1", "amd64", "Depends: missing-thing (>= 2)\n", "Needs something absent"),
    ("tools-doc", "1:0.9~rc1-2", "all", "Conflicts: tools-doc-old\nBreaks: hello (<< 2.0)\n", "Tool manuals"),
    ("arm-only", "1.0-1", "arm64", "", "Not for this machine"),
    ("selfish", "1.0-1", "amd64", "Depends: rival | greet-data, rival\n", "Needs a package that refuses it"),
    ("rival", "1.0-1", "all", "Conflicts: selfish\n", "Refuses selfish"),
    ("hooked", "1.0-1", "all", "", "Runs maintainer scripts"),
]
packages = ""
for name, ver, arch, extra, desc in stanzas:
    control = "Package: %s\nVersion: %s\nArchitecture: %s\n%sDescription: %s\n" % (name, ver, arch, extra, desc)
    deb = ar([("debian-binary", b"2.0\n"),
              ("control.tar.xz", lzma.compress(tar_bytes([("./control", control.encode())] + (
                  [("./" + sc, ("#!/bin/sh\necho \"$DPKG_MAINTSCRIPT_NAME $*\" >> /etc/hooks\n").encode())
                   for sc in ("preinst", "postinst", "prerm", "postrm")] if name == "hooked" else []), gz=False))),
              ("data.tar.xz", lzma.compress(tar_bytes(files_for(name, ver), gz=False)))])
    fname = "pool/main/%s/%s_%s_%s.deb" % (name[0], name, ver.split(":")[-1], arch)
    write(os.path.join(deb_root, fname), deb)
    packages += ("Package: %s\nVersion: %s\nArchitecture: %s\n%sFilename: %s\nSize: %d\nSHA256: %s\n"
                 "Description: %s\n long text\n .\n more\n\n"
                 % (name, ver, arch, extra, fname, len(deb), hashlib.sha256(deb).hexdigest(), desc))
pxz = lzma.compress(packages.encode(), format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64)
write(os.path.join(deb_root, "dists", "stable", "main", "binary-amd64", "Packages.xz"), pxz)
release = ("Origin: Test\nSuite: stable\nDate: Sat, 01 Jan 2026 00:00:00 UTC\n"
           "Valid-Until: Wed, 01 Jan 2098 00:00:00 UTC\nSHA256:\n %s %d main/binary-amd64/Packages.xz\n"
           " %s %d main/binary-amd64/Packages\n"
           % (hashlib.sha256(pxz).hexdigest(), len(pxz), hashlib.sha256(packages.encode()).hexdigest(), len(packages)))
write(os.path.join(deb_root, "dists", "stable", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=release.encode()))
write(os.path.join(deb_root, "dists", "tampered", "InRelease"),
      gpg("-u", "repo@test", "--clearsign", data=release.replace("Suite: stable", "Suite: tampered").encode()))
write(os.path.join(deb_root, "dists", "tampered", "main", "binary-amd64", "Packages.xz"),
      lzma.compress(packages.replace("2.10-3", "9.99-1").encode(), format=lzma.FORMAT_XZ))
write(os.path.join(deb_root, "older-InRelease"), gpg("-u", "repo@test", "--clearsign", data=release.replace(
    "Date: Sat, 01 Jan 2026", "Date: Wed, 01 Jan 2025").encode()))
write(os.path.join(deb_root, "dists", "wrong", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=release.encode()))
ucontrol = "Package: libgreet\nVersion: 1.6-1\nArchitecture: amd64\nDescription: Greeting library\n"
udeb = ar([("debian-binary", b"2.0\n"),
           ("control.tar.xz", lzma.compress(tar_bytes([("./control", ucontrol.encode())], gz=False))),
           ("data.tar.xz", lzma.compress(tar_bytes(files_for("libgreet", "1.6-1"), gz=False)))])
write(os.path.join(deb_root, "pool/main/l/libgreet_1.6-1_amd64.deb"), udeb)
upk = ("Package: libgreet\nVersion: 1.6-1\nArchitecture: amd64\nFilename: pool/main/l/libgreet_1.6-1_amd64.deb\n"
       "Size: %d\nSHA256: %s\nDescription: Greeting library\n\n" % (len(udeb), hashlib.sha256(udeb).hexdigest()))
ncontrol = "Package: needs-new\nVersion: 1.0-1\nArchitecture: amd64\nDescription: Needs a newer library\n"
ndeb = ar([("debian-binary", b"2.0\n"),
           ("control.tar.xz", lzma.compress(tar_bytes([("./control", ncontrol.encode())], gz=False))),
           ("data.tar.xz", lzma.compress(tar_bytes(files_for("needs-new", "1.0-1"), gz=False)))])
write(os.path.join(deb_root, "pool/main/n/needs-new_1.0-1_amd64.deb"), ndeb)
upk += ("Package: needs-new\nVersion: 1.0-1\nArchitecture: amd64\nDepends: libgreet (>= 1.6)\n"
        "Filename: pool/main/n/needs-new_1.0-1_amd64.deb\nSize: %d\nSHA256: %s\nDescription: Needs a newer library\n\n"
        % (len(ndeb), hashlib.sha256(ndeb).hexdigest()))
uxz = lzma.compress(upk.encode(), format=lzma.FORMAT_XZ)
write(os.path.join(deb_root, "dists", "updates", "main", "binary-amd64", "Packages.xz"), uxz)
urel = ("Suite: updates\nDate: Sat, 01 Jan 2026 00:00:00 UTC\nSHA256:\n %s %d main/binary-amd64/Packages.xz\n"
        % (hashlib.sha256(uxz).hexdigest(), len(uxz)))
write(os.path.join(deb_root, "dists", "updates", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=urel.encode()))
expired = release.replace("2098", "2020").replace("Suite: stable", "Suite: old")
write(os.path.join(deb_root, "dists", "old", "InRelease"), gpg("-u", "repo@test", "--clearsign", data=expired.encode()))
write(os.path.join(deb_root, "dists", "old", "main", "binary-amd64", "Packages.xz"), pxz)

write(os.path.join(out, "keys", "thirdparty", "other.asc"), gpg("--export", "--armor", "other@test"))
tp_root = os.path.join(out, "thirdparty")
tcontrol = "Package: extra-tool\nVersion: 0.5-1\nArchitecture: amd64\nDescription: Third-party tool\n"
tdeb = ar([("debian-binary", b"2.0\n"),
           ("control.tar.xz", lzma.compress(tar_bytes([("./control", tcontrol.encode())], gz=False))),
           ("data.tar.xz", lzma.compress(tar_bytes(files_for("extra-tool", "0.5-1"), gz=False)))])
write(os.path.join(tp_root, "pool/extra-tool_0.5-1_amd64.deb"), tdeb)
tpk = ("Package: extra-tool\nVersion: 0.5-1\nArchitecture: amd64\nDepends: libgreet (>= 1.2)\n"
       "Filename: pool/extra-tool_0.5-1_amd64.deb\nSize: %d\nSHA256: %s\nDescription: Third-party tool\n\n"
       % (len(tdeb), hashlib.sha256(tdeb).hexdigest()))
tgz = gzip.compress(tpk.encode(), mtime=0)
write(os.path.join(tp_root, "dists", "stable", "main", "binary-amd64", "Packages.gz"), tgz)
trel = ("Suite: stable\nDate: Sat, 01 Jan 2026 00:00:00 UTC\nSHA256:\n %s %d main/binary-amd64/Packages.gz\n"
        % (hashlib.sha256(tgz).hexdigest(), len(tgz)))
write(os.path.join(tp_root, "dists", "stable", "InRelease"), gpg("-u", "other@test", "--clearsign", data=trel.encode()))

arch_base = os.path.join(out, "arch", "core", "os", "x86_64")
arch_files = []
for name, ver, deps, desc, signer in [("hello", "2.12-1", ["libgreet>=1.5", "sh"], "Friendly greeter", "repo@test"),
                                      ("libgreet", "1.5-2", [], "Greeting library", "repo@test"),
                                      ("tiny-sh", "1.0-1", [], "A shell provider", "repo@test"),
                                      ("any-data", "3-1", [], "Shared data", "repo@test"),
                                      ("hooked", "1.0-1", [], "Runs maintainer scripts", "repo@test"),
                                      ("base-devel", "1-1", [], "Build tools", "repo@test"),
                                      ("compat-greet", "1.0-1", [], "Also answers to libgreet", "repo@test"),
                                      ("forged", "1.0-1", [], "Signed by an unknown key", "other@test")]:
    arch = "any" if name == "any-data" else "x86_64"
    fname = "%s-%s-%s.pkg.tar.zst" % (name, ver, arch)
    pkginfo = "pkgname = %s\npkgver = %s\n" % (name, ver)
    install = [(".INSTALL", b"post_install() { echo \"post_install $*\" >> /etc/hooks; }\n"
                            b"pre_remove() { echo \"pre_remove $*\" >> /etc/hooks; }\n")] if name == "hooked" else []
    raw = tar_bytes([(".PKGINFO", pkginfo.encode())] + install + files_for(name, ver), gz=False)
    pkg = subprocess.run(["zstd", "-q", "-c"], input=raw, check=True, capture_output=True).stdout
    write(os.path.join(arch_base, fname), pkg)
    sig = gpg("-u", signer, "--detach-sign", data=pkg)
    desc_text = "%%FILENAME%%\n%s\n\n%%NAME%%\n%s\n\n%%VERSION%%\n%s\n\n%%DESC%%\n%s\n\n%%CSIZE%%\n%d\n\n" \
                "%%SHA256SUM%%\n%s\n\n%%PGPSIG%%\n%s\n\n%%ARCH%%\n%s\n\n" % (
                    fname, name, ver, desc, len(pkg), hashlib.sha256(pkg).hexdigest(),
                    base64.b64encode(sig).decode(), arch)
    if deps:
        desc_text += "%%DEPENDS%%\n%s\n\n" % "\n".join(deps)
    if name == "libgreet":
        desc_text += "%PROVIDES%\nlibgreet.so=1-64\n\n"
    if name == "tiny-sh":
        desc_text += "%PROVIDES%\nsh\n\n"
    if name == "compat-greet":
        desc_text += "%PROVIDES%\nlibgreet=1.5-2\n\n"
    arch_files.append(("%s-%s/" % (name, ver), None))
    arch_files.append(("%s-%s/desc" % (name, ver), desc_text.encode()))
write(os.path.join(arch_base, "core.db"), tar_bytes(arch_files))

aur_root = os.path.join(out, "aur")
pkgbuild = (b"pkgname=hello-aur\npkgver=1.0\npkgrel=1\n"
            b"package() { mkdir -p \"$pkgdir/usr/share/hello-aur\"; echo built > \"$pkgdir/usr/share/hello-aur/version\"; }\n")
write(os.path.join(aur_root, "cgit", "aur.git", "snapshot", "hello-aur.tar.gz"),
      tar_bytes([("hello-aur/", None), ("hello-aur/PKGBUILD", pkgbuild)]))
meta = ('[\n{"ID":1,"Name":"hello-aur","PackageBase":"hello-aur","Version":"1.0-1",'
        '"Description":"Caf\\u00e9 \\"quoted\\" \\ud83d\\ude00","URL":null,"NumVotes":3,"Popularity":0.5,'
        '"OutOfDate":null,"URLPath":"/cgit/aur.git/snapshot/hello-aur.tar.gz","Depends":["libgreet>=1.5"],'
        '"MakeDepends":["any-data"],"Provides":["libgreet","hello-tools=1.0"],"Keywords":[],'
        '"Extra":{"a":[1,{"b":"}"}]},"License":["MIT"]},\n'
        '{"ID":5,"Name":"weird","Version":"1-1","URLPath":"/cgit/aur.git/snapshot/weird.tar.gz","Depends":"x"},\n'
        '{"ID":6,"Name":"half","Version":"1-1","Description":"a\\ud800b\\ud800\\n","URLPath":"/cgit/aur.git/snapshot/half.tar.gz"},\n'
        '{"ID":2,"Name":"hello","Version":"9.0-1","URLPath":"/cgit/aur.git/snapshot/hello.tar.gz"},\n'
        '{"ID":3,"Name":"evil","Version":"1-1","URLPath":"/cgit/aur.git/snapshot/../../evil.tar.gz"},\n'
        '{"ID":4,"Name":"nopath","Version":"1-1","URLPath":null}\n]\n')
write(os.path.join(aur_root, "packages-meta-ext-v1.json.gz"), gzip.compress(meta.encode(), mtime=0))

key = os.path.join(home, "apk.rsa")
subprocess.run(["openssl", "genrsa", "-out", key, "2048"], check=True, capture_output=True)
pub = subprocess.run(["openssl", "rsa", "-in", key, "-pubout"], check=True, capture_output=True).stdout
write(os.path.join(out, "keys", "alpine", "test@bishop-1.rsa.pub"), pub)


def rsa_sign(data):
    return subprocess.run(["openssl", "dgst", "-sha1", "-sign", key], input=data, check=True,
                          capture_output=True).stdout


apk_dir = os.path.join(out, "alpine", "main", "x86_64")
index = ""
for name, ver, deps, prov, desc in [("hello", "2.12-r0", "so:libgreet.so.1 libgreet>=1.2 !hello-old", "",
                                     "Friendly greeter"),
                                    ("libgreet", "1.5-r1", "", "so:libgreet.so.1=1.5", "Greeting library"),
                                    ("hello-old", "1.0-r0", "", "", "Old greeter"),
                                    ("swapped", "1.0-r0", "", "", "Data does not match its control part"),
                                    ("hooked", "1.0-r0", "", "", "Runs maintainer scripts")]:
    data = tar_bytes(files_for(name, ver))
    claimed = data
    if name == "swapped":
        data = tar_bytes(files_for("other", ver))
    pkginfo = "pkgname = %s\npkgver = %s\ndatahash = %s\n" % (name, ver, hashlib.sha256(claimed).hexdigest())
    scripts = [(sc, ("#!/bin/sh\necho \"%s $*\" >> /etc/hooks\n" % sc).encode())
               for sc in (".post-install", ".pre-deinstall")] if name == "hooked" else []
    control = tar_bytes([(".PKGINFO", pkginfo.encode())] + scripts, end=False)
    signature = tar_bytes([(".SIGN.RSA.test@bishop-1.rsa.pub", rsa_sign(control))], end=False)
    write(os.path.join(apk_dir, "%s-%s.apk" % (name, ver)), signature + control + data)
    index += "C:Q1%s\nP:%s\nV:%s\nA:x86_64\nS:%d\nT:%s\n" % (
        base64.b64encode(hashlib.sha1(control).digest()).decode(), name, ver,
        len(signature + control + data), desc)
    if deps:
        index += "D:%s\n" % deps
    if prov:
        index += "p:%s\n" % prov
    index += "\n"
content = tar_bytes([("DESCRIPTION", b"test"), ("APKINDEX", index.encode())])
signature = tar_bytes([(".SIGN.RSA.test@bishop-1.rsa.pub", rsa_sign(content))])
write(os.path.join(apk_dir, "APKINDEX.tar.gz"), signature + content)
forged = tar_bytes([("DESCRIPTION", b"test"), ("APKINDEX", index.replace("2.12-r0", "9.99-r0").encode())])
write(os.path.join(out, "alpine", "bad", "x86_64", "APKINDEX.tar.gz"), signature + forged)
older = tar_bytes([("DESCRIPTION", b"test"), ("APKINDEX", index.encode())], mtime=1600000000)
write(os.path.join(out, "alpine", "older-APKINDEX.tar.gz"),
      tar_bytes([(".SIGN.RSA.test@bishop-1.rsa.pub", rsa_sign(older))]) + older)
subprocess.run(["gpgconf", "--homedir", home, "--kill", "all"], check=False)
shutil.rmtree(home)
print("fixtures written to", out, file=sys.stderr)
