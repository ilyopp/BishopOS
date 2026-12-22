#!/bin/sh
set -e
top=$(cd "$(dirname "$0")/.." && pwd)
work=${BISHOP_WORK:-$HOME/.cache/bishop}
stage=$work/stage
cd "$top"
make -s out/initramfs.cpio sysroot build/usr/bin/tcc
mkdir -p "$stage/bin" "$stage/sbin" "$stage/usr/bin" "$stage/usr/lib" "$work/repo"
cp -a build/rootfs/bin/. "$stage/bin/"
ln -sfn bsh "$stage/bin/sh"
cp build/rootfs/sbin/init "$stage/sbin/init"
cp -a build/sysroot/usr/lib/. "$stage/usr/lib/"
cp build/usr/bin/tcc "$stage/usr/bin/tcc"
ln -sfn tcc "$stage/usr/bin/cc"
for p in ${BASE:-filesystem bsh utils bpk libc init make bedit tcc ca-certificates tzdata}; do
	BISHOP_TREE=$stage PATH=$top/build/rootfs/bin:$PATH "$top/build/rootfs/bin/bpk" build -o "$work/repo" "recipes/$p" > /dev/null
done
"$top/build/rootfs/bin/bpk" index "$work/repo"
