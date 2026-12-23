#!/bin/sh
{
set -e
ports=$(cd "$(dirname "$0")" && pwd)
repo=${BISHOP_WORK:-$HOME/.cache/bishop}/repo
[ $# -gt 0 ] || set -- $(cd "$ports" && ls -d */ | tr -d /)
base="filesystem bsh utils bpk libc init make bedit tcc ca-certificates tzdata bpk-keys firmware linux bishop-src"
doing=" "

field() {
	RECIPE=$ports/$1 SRC=/ PKG=/ sh -c '. "$RECIPE/recipe" > /dev/null; echo "$depends $makedepends $devdepends"'
}

version() {
	RECIPE=$ports/$1 SRC=/ PKG=/ sh -c '. "$RECIPE/recipe" > /dev/null; printf "%s\t%s" "$version" "$release"'
}

need() {
	for want; do
		case " $base " in *" $want "*) continue ;; esac
		port=$want
		[ -d "$ports/$port" ] || port=${want%-*}
		[ -d "$ports/$port" ] || { echo "$want: no port makes it" >&2; exit 1; }
		grep -q "^$want	$(version "$port")	" "$repo/INDEX" && continue
		case $doing in *" $port "*) continue ;; esac
		doing="$doing$port "
		(need $(field "$port"))
		sh "$ports/build.sh" "$port"
	done
}

need "$@"
exit
}
