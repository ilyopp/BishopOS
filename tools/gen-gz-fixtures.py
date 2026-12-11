import os, struct, sys, zlib

out = sys.argv[1] if len(sys.argv) > 1 else "tests/data"


def deflate(data, level=6, strategy=zlib.Z_DEFAULT_STRATEGY):
    c = zlib.compressobj(level, zlib.DEFLATED, -15, 8, strategy)
    return c.compress(data) + c.flush()


def member(data, flags=0, extra=b"", name=b"", comment=b"", body=None):
    h = b"\x1f\x8b\x08" + bytes([flags]) + struct.pack("<I", 1700000000) + b"\x00\x03"
    if flags & 4:
        h += struct.pack("<H", len(extra)) + extra
    if flags & 8:
        h += name + b"\0"
    if flags & 16:
        h += comment + b"\0"
    if flags & 2:
        h += struct.pack("<H", zlib.crc32(h) & 0xFFFF)
    body = deflate(data) if body is None else body
    return h + body + struct.pack("<II", zlib.crc32(data), len(data) & 0xFFFFFFFF)


text = b"".join(b"line %d of the sample text\n" % i for i in range(2000))


def put(name, data):
    with open(os.path.join(out, name), "wb") as f:
        f.write(data)


put("fields.gz", member(b"all header fields\n", 4 | 8 | 16 | 2, b"AB\x02\x00xy", b"orig.txt", b"a comment"))
put("multi.gz", member(b"first\n") + member(b"second\n", body=deflate(b"second\n", 0)) +
    member(text, body=deflate(text, 9, zlib.Z_FIXED)))
good = member(text)
put("badcrc.gz", good[:-8] + struct.pack("<II", 0, len(text)))
put("truncated.gz", good[: len(good) // 2])
put("garbage.gz", member(b"payload\n") + b"not gzip data")
