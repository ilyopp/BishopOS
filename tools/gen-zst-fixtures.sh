#!/bin/sh
set -e
out=${1:-tests/data}
work=$(mktemp -d)
seq 1 5000 > "$work/nums"
{ printf 'first frame\n' | zstd -q --no-check; printf '\x50\x2a\x4d\x18\x04\x00\x00\x00skip'; zstd -q -19 -c "$work/nums"; } > "$out/multi.zst"
zstd -q -c "$work/nums" > "$work/good.zst"
python3 -c "
g=open('$work/good.zst','rb').read()
d=bytearray(g); d[-2]^=1; open('$out/badsum.zst','wb').write(d)
d=bytearray(g); d[len(d)//2]^=0x40; open('$out/corrupt.zst','wb').write(d)
open('$out/truncated.zst','wb').write(g[:-20])"
python3 -c "
import struct
open('$out/dictid.zst','wb').write(struct.pack('<I',0xfd2fb528)+bytes([0x21,0x01,0x05])+bytes([1,0,0]))"
rm -r "$work"
