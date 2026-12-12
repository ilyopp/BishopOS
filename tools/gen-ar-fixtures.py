import os, sys

out = sys.argv[1] if len(sys.argv) > 1 else "tests/data"


def member(name, data, mode=0o100644, mtime=1700000000):
    h = name.ljust(16).encode() + b"%-12d%-6d%-6d%-8o%-10d`\n" % (mtime, 0, 0, mode, len(data))
    return h + data + (b"\n" if len(data) % 2 else b"")


names = "a-rather-long-member-name.txt/\nanother-long-member-name.bin/\n"
gnu = b"!<arch>\n" + member("//", names.encode()) + member("short.txt/", b"short\n") + \
    member("/0", b"long one\n") + member("/31", b"x" * 7, 0o100755)
open(os.path.join(out, "gnu.a"), "wb").write(gnu)
bsd = b"!<arch>\n" + member("#1/25", b"a-bsd-style-long-name.txt" + b"bsd data\n")
open(os.path.join(out, "bsd.a"), "wb").write(bsd)
deb = b"!<arch>\n" + member("debian-binary", b"2.0\n") + member("control.tar.gz", b"ctl") + \
    member("data.tar.xz", b"data\n")
open(os.path.join(out, "pkg.deb"), "wb").write(deb)
evil = b"!<arch>\n" + member("../escape/", b"no\n") + member("ok", b"fine\n")
open(os.path.join(out, "evil.a"), "wb").write(evil)
