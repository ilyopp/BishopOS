version=$(cat "$RECIPE/../VERSION")
BISHOP_SRC=${BISHOP_SRC:-/usr/src/bishop}

build() {
	[ -n "$BISHOP_TREE" ] && return
	make -s -C "$BISHOP_SRC" -f native.mk O="$SRC/out" DESTDIR="$SRC/root" install
}

tree() {
	if [ -n "$BISHOP_TREE" ]; then
		echo "$BISHOP_TREE"
	else
		echo "$SRC/root"
	fi
}

take() {
	t=$(tree)
	for p; do
		mkdir -p "$PKG/$(dirname "$p")"
		cp -a "$t/$p" "$PKG/$p"
	done
}
