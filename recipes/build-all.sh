set -e
if [ $# -ne 1 ]; then
	echo "usage: sh build-all.sh output-dir" >&2
	exit 2
fi
mkdir -p "$1"
out=$(cd "$1" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
if [ -z "$BISHOP_TREE" ]; then
	work=$(mktemp -d)
	make -s -C "${BISHOP_SRC:-/usr/src/bishop}" -f native.mk O="$work/out" DESTDIR="$work/root" install
	BISHOP_TREE=$work/root
	export BISHOP_TREE
fi
for r in "$here"/*; do
	[ "$r" = "$here/linux" ] && [ ! -f "$BISHOP_TREE/boot/bishop.efi" ] && continue
	[ "$r" = "$here/firmware" ] && [ ! -f "$BISHOP_TREE/boot/firmware.list" ] && continue
	[ -f "$r/recipe" ] && bpk build -o "$out" "$r"
done
bpk index "$out"
