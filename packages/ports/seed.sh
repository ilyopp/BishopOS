#!/bin/sh
set -e
ports=$(cd "$(dirname "$0")" && pwd)
work=${BISHOP_WORK:-$HOME/.cache/bishop}
sys=$work/boot/sys
mkdir -p "$sys/bin" "$sys/sbin" "$sys/etc" "$sys/root" "$sys/tmp" "$sys/var/lib/bpk"
cp -a "$ports/../../build/rootfs/bin/." "$sys/bin/"
ln -sfn bsh "$sys/bin/sh"
ln -sfn ../../bin/env "$sys/usr/bin/env"
rm -f "$sys/bin/make"
printf 'root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/nonexistent:/sbin/nologin\n' > "$sys/etc/passwd"
printf 'root:x:0:\nnogroup:x:65534:\n' > "$sys/etc/group"
for p in ${SEED:-zlib m4 perl libffi expat ncurses bison gawk ninja gnumake gmp mpfr mpc openssl python linux-headers glibc binutils gcc meson}; do
	[ -e "$work/boot/done/seed-$p" ] && continue
	sh "$ports/build.sh" --seed "$p"
	touch "$work/boot/done/seed-$p"
done
