import os
import struct
import sys

SECTOR = 512
PER_CLUSTER = 4
ROOT_ENTRIES = 512


def short_name(name):
    base, _, ext = name.upper().partition(".")
    if not base or len(base) > 8 or len(ext) > 3 or any(c in base + ext for c in ' "*+,/:;<=>?[\\]|'):
        sys.exit("mkfat.py: %s is not an 8.3 name" % name)
    return (base.ljust(8) + ext.ljust(3)).encode()


def entry(name, attr, cluster, size):
    return struct.pack("<11sBBBHHHHHHHI", name, attr, 0, 0, 0, 0x5821, 0x5821, 0, 0, 0x5821, cluster, size)


def build(path, size_mib, tree, hidden):
    total = size_mib * 1024 * 1024 // SECTOR
    root_sectors = ROOT_ENTRIES * 32 // SECTOR
    fat_sectors = 1
    while True:
        clusters = (total - 1 - 2 * fat_sectors - root_sectors) // PER_CLUSTER
        need = ((clusters + 2) * 2 + SECTOR - 1) // SECTOR
        if need <= fat_sectors:
            break
        fat_sectors = need
    if not 4085 <= clusters < 65525:
        sys.exit("mkfat.py: size gives %d clusters, not FAT16" % clusters)
    data_start = 1 + 2 * fat_sectors + root_sectors
    csize = PER_CLUSTER * SECTOR
    fat = [0xFFF8, 0xFFFF]
    data = {}

    def alloc(blob):
        n = max(1, (len(blob) + csize - 1) // csize)
        first = len(fat)
        if first + n - 2 > clusters:
            sys.exit("mkfat.py: files do not fit")
        for i in range(n):
            fat.append(first + i + 1 if i < n - 1 else 0xFFFF)
            data[first + i] = blob[i * csize:(i + 1) * csize]
        return first

    def directory(node, parent, self_cluster):
        entries = []
        if self_cluster is not None:
            entries.append(entry(b".          ", 0x10, self_cluster, 0))
            entries.append(entry(b"..         ", 0x10, parent, 0))
        for name in sorted(node):
            item = node[name]
            if isinstance(item, dict):
                first = len(fat)
                n = max(1, ((len(item) + 2) * 32 + csize - 1) // csize)
                if first + n - 2 > clusters:
                    sys.exit("mkfat.py: files do not fit")
                for i in range(n):
                    fat.append(first + i + 1 if i < n - 1 else 0xFFFF)
                blob = directory(item, self_cluster or 0, first)
                for i in range(n):
                    data[first + i] = blob[i * csize:(i + 1) * csize]
                entries.append(entry(short_name(name), 0x10, first, 0))
            else:
                blob = open(item, "rb").read()
                entries.append(entry(short_name(name), 0x20, alloc(blob) if blob else 0, len(blob)))
        return b"".join(entries)

    root = directory(tree, 0, None)
    if len(root) > ROOT_ENTRIES * 32:
        sys.exit("mkfat.py: too many files in the root directory")
    boot = bytearray(SECTOR)
    boot[0:3] = b"\xeb\x3c\x90"
    boot[3:11] = b"BISHOP  "
    struct.pack_into("<HBHBHHBHHHII", boot, 11, SECTOR, PER_CLUSTER, 1, 2, ROOT_ENTRIES, 0, 0xF8, fat_sectors, 63,
                     255, hidden, total)
    struct.pack_into("<BBBI11s8s", boot, 36, 0x80, 0, 0x29, 0x42495348, b"BISHOP-ESP ", b"FAT16   ")
    boot[510:512] = b"\x55\xaa"
    with open(path, "wb") as f:
        f.truncate(total * SECTOR)
        f.write(boot)
        table = b"".join(struct.pack("<H", v) for v in fat)
        for i in range(2):
            f.seek((1 + i * fat_sectors) * SECTOR)
            f.write(table)
        f.seek((1 + 2 * fat_sectors) * SECTOR)
        f.write(root)
        for c, blob in data.items():
            f.seek((data_start + (c - 2) * PER_CLUSTER) * SECTOR)
            f.write(blob)


def main():
    if len(sys.argv) < 5 or (len(sys.argv) - 4) % 2:
        sys.exit("usage: mkfat.py IMAGE SIZE_MIB HIDDEN_SECTORS [PATH/IN/FAT FILE]...")
    tree = {}
    for dest, src in zip(sys.argv[4::2], sys.argv[5::2]):
        parts = dest.strip("/").split("/")
        node = tree
        for p in parts[:-1]:
            node = node.setdefault(p, {})
        node[parts[-1]] = src
    build(sys.argv[1], int(sys.argv[2]), tree, int(sys.argv[3]))


main()
