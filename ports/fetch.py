#!/usr/bin/env python3
"""Find the current version of a program and check its source archive.

usage: fetch.py NAME...

The version, address and SHA-512 come from Alpine's build files (a git clone of
aports, $APORTS or ~/.cache/bishop/aports), read as text and never run. The archive is downloaded into bpk's source cache, compared with
that SHA-512, and the three lines a Bishop recipe needs are printed.
"""
import hashlib
import os
import re
import sys
import urllib.request

APORTS = os.environ.get("APORTS") or os.path.expanduser("~/.cache/bishop/aports")
CACHE = os.environ.get("BPK_SOURCES") or os.path.expanduser("~/.cache/bpk/sources")


def get(url):
    request = urllib.request.Request(url, headers={"User-Agent": "bpk"})
    with urllib.request.urlopen(request, timeout=120) as answer:
        return answer.read()


def build_file(name):
    for part in ("main", "community", "testing"):
        path = os.path.join(APORTS, part, name, "APKBUILD")
        if os.path.exists(path):
            with open(path) as file:
                return file.read()
    return None


def expand(text, known):
    def one(match):
        name, op = match.group(1) or match.group(2), match.group(3) or ""
        value = known.get(name, "")
        if op.startswith("%%"):
            return value.split(op[2:].rstrip("*"))[0] if op[2:].rstrip("*") else value
        if op.startswith("%"):
            cut = op[1:].rstrip("*")
            return value.rsplit(cut, 1)[0] if cut and cut in value else value
        if op.startswith("//"):
            old, _, new = op[2:].partition("/")
            return value.replace(old, new)
        if op.startswith("/"):
            old, _, new = op[1:].partition("/")
            return value.replace(old, new, 1)
        return value
    return re.sub(r"\$(?:(\w+)|\{(\w+)([^}]*)\})", one, text)


def read(name):
    text = build_file(name)
    if text is None:
        return None
    known = {}
    for match in re.finditer(r'^(_?[a-zA-Z]\w*)=("([^"]*)"|\S*)', text, re.M):
        value = match.group(3) if match.group(3) is not None else match.group(2)
        known[match.group(1)] = expand(value, known)
    sums = dict((n, s) for s, n in re.findall(r"^([0-9a-f]{128})  (\S+)", text, re.M))
    urls = [w for w in known.get("source", "").split() if "://" in w]
    patches = [w for w in known.get("source", "").split() if "://" not in w]
    return known, urls, sums, patches


def main():
    os.makedirs(CACHE, exist_ok=True)
    bad = 0
    for name in sys.argv[1:]:
        found = read(name)
        if not found:
            print("%s: not found" % name, file=sys.stderr)
            bad = 1
            continue
        known, urls, sums, patches = found
        print("# %s" % name)
        print("version=%s" % known.get("pkgver"))
        for spec in urls:
            file, _, url = spec.rpartition("::")
            file = file or url.rsplit("/", 1)[1]
            try:
                data = get(url)
            except OSError as error:
                print("%s: %s" % (url, error), file=sys.stderr)
                bad = 1
                continue
            if hashlib.sha512(data).hexdigest() != sums.get(file):
                print("%s: differs from the checksum Alpine lists" % url, file=sys.stderr)
                bad = 1
                continue
            digest = hashlib.sha256(data).hexdigest()
            with open(os.path.join(CACHE, "%s-%s" % (digest[:16], file)), "wb") as out:
                out.write(data)
            print('source="%s"' % spec)
            print('sha256sums="%s"' % digest)
        print("# makedepends: %s" % " ".join(known.get("makedepends", "").split()))
        if patches:
            print("# local files: %s" % " ".join(patches))
    return bad


if __name__ == "__main__":
    sys.exit(main())
