#!/bin/sh
{
set -e
umask 022
ports=$(cd "$(dirname "$0")" && pwd)
work=${BISHOP_WORK:-$HOME/.cache/bishop}
bishop=${BISHOP_BIN:-$ports/../../build/rootfs/bin}
seed=
[ "$1" = --seed ] && { seed=1; shift; }
[ $# -gt 0 ] || { echo "usage: build.sh [--seed] port..." >&2; exit 2; }
export BPK_SOURCES=${BPK_SOURCES:-$HOME/.cache/bpk/sources}
repo=$work/repo
mkdir -p "$repo" "$work/log" "$work/roots" "$BPK_SOURCES"
[ -f "$repo/INDEX" ] || : > "$repo/INDEX"
base="filesystem bsh utils bpk glibc"

sources() {
	set -- $(RECIPE=$recipe SRC=/ PKG=/ sh -c '. "$RECIPE/recipe" > /dev/null; set -- $sha256sums; for s in $source; do echo "$s $1"; shift; done')
	while [ $# -gt 1 ]; do
		url=${1##*::}
		name=${1%%::*}
		[ "$name" = "$1" ] && name=${1##*/}
		file=$BPK_SOURCES/$(echo "$2" | cut -c1-16)-$name
		case $url in
		https://*)
			if [ ! -f "$file" ]; then
				curl -fsSL --retry 5 --retry-all-errors --connect-timeout 30 -o "$file.part" "$url"
				echo "$2  $file.part" | sha256sum -c --quiet -
				mv "$file.part" "$file"
			fi
			;;
		esac
		shift 2
	done
}

for port; do
	recipe=$(echo "$ports"/*/"$port")
	[ -f "$recipe/recipe" ] || { echo "$port: no such port" >&2; exit 1; }
	sources
	PATH=$bishop:$PATH "$bishop/bpk" build -s "$recipe"
	root=$work/roots/$port
	rm -rf "$root"
	mkdir -p "$root/upper" "$root/work" "$root/tree" "$root/out"
	if [ "$seed" ]; then
		lower=$work/boot/sys
	else
		lower=$root/lower
		mkdir -p "$lower"
		needs=$(RECIPE=$recipe SRC=/ PKG=/ sh -c '. "$RECIPE/recipe" > /dev/null; echo "$makedepends"')
		PATH=$bishop:$PATH "$bishop/bpk" -r "$lower" -R "$repo" -y install $base $needs > "$work/log/$port.root" 2>&1 ||
			{ tail "$work/log/$port.root" >&2; exit 1; }
	fi
	echo "building $port"
	if ! nice -n 10 unshare -r -m -n -p -f sh "$ports/inside.sh" "$root" "$lower" "$ports" "${recipe#"$ports"/}" "$BPK_SOURCES" > "$work/log/$port" 2>&1; then
		tail -30 "$work/log/$port" >&2
		echo "$port failed, see $work/log/$port" >&2
		exit 1
	fi
	for made in "$root"/out/*.bpk; do
		kept=${made##*/}
		kept=${kept%-*-*}
		for old in "$repo/$kept"-[0-9]*.bpk; do
			[ ! -f "$old" ] || rm "$old"
		done
		mv "$made" "$repo/"
	done
	PATH=$bishop:$PATH "$bishop/bpk" index "$repo" > /dev/null
	if [ "$seed" ]; then
		PATH=$bishop:$PATH "$bishop/bpk" -f -n -r "$lower" -y install "$repo/$port"-[0-9]*.bpk $(ls "$repo/$port"-dev-[0-9]*.bpk "$repo/$port"-libs-[0-9]*.bpk 2> /dev/null) > "$work/log/$port.root" 2>&1 ||
			{ tail "$work/log/$port.root" >&2; exit 1; }
	fi
	rm -rf "$root"
done
exit
}
