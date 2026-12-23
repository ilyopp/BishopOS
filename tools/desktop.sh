set -e
out=$1 repo=${BISHOP_REPO:-$HOME/.cache/bishop/repo}
shift
tmp=$(mktemp -d)
bpk -r "$tmp" -R out/packages -y install filesystem libc bsh utils bpk init firmware > /dev/null
bpk -r "$tmp" -R "$repo" -y install "$@" > "$tmp.log"
rm -rf "$out" "$tmp"
mkdir -p "$out"
sed -n 's/^installed \([^ ]*\) \(.*\)/\1-\2.bpk/p' "$tmp.log" | while read -r f; do
	cp "$repo/$f" "$out/"
done
rm "$tmp.log"
bpk index "$out"
