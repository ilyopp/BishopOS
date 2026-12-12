#!/bin/sh
set -e
out=${1:-tests/data}
work=$(mktemp -d)
python3 -c "
import random; random.seed(7)
b=bytearray()
for i in range(3000):
    b += bytes([0x55,0x48,0x89,0xe5,0xe8]) + random.randrange(1<<20).to_bytes(4,'little') + bytes([0xc3])
open('$work/code.bin','wb').write(b)"
printf 'first stream\n' | xz --check=crc32 > "$work/a.xz"
printf 'second stream\n' | xz --check=sha256 --delta=dist=2 --lzma2 > "$work/b.xz"
{ cat "$work/a.xz"; printf '\0\0\0\0'; cat "$work/b.xz"; } > "$out/multi.xz"
xz --x86 --lzma2 -c "$work/code.bin" > "$out/bcj.xz"
seq 1 3000 | xz -c > "$work/good.xz"
python3 -c "
g=open('$work/good.xz','rb').read()
d=bytearray(g); d[len(d)//2]^=0x40; open('$out/corrupt.xz','wb').write(d)
open('$out/truncated.xz','wb').write(g[:-30])
open('$out/padding.xz','wb').write(g+b'\0\0\0')"
mkdir -p "$work/tree/dir"
printf 'inside\n' > "$work/tree/dir/file"
ln -s file "$work/tree/dir/link"
tar --owner=0 --group=0 --numeric-owner --mtime=@1700000000 --sort=name -cf - -C "$work/tree" dir | xz -q -c > "$out/tree.tar.xz"
rm -r "$work"
