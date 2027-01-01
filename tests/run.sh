#!/bin/sh
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${BIN:-$root/build/rootfs/bin}
TESTDATA=$root/tests/data
export TESTDATA

run_script() {
	cp "$1" "$work/$name.bsh"
	mkdir "$work/w"
	(cd "$work/w" && env -i --default-signal=PIPE TZ=UTC0 PATH="$bin" HOME="$work/w" TESTDATA="$TESTDATA" "$bin/bsh" "../$name.bsh") > "$work.out" 2>&1
}

run_program() {
	${LIBC_CC:-gcc -O0 -w -static -nostdlib -nostdinc -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -no-pie
		-I$root/system/libc/include $root/build/system/libc/arch/x86_64/crt0.o} "$1" ${LIBC_LIBS:-$root/out/libc.a -lgcc} -o "$work/t" &&
		"$work/t" > "$work.out" 2>&1
}

run_one() {
	name=$(basename "${1%.*}")
	work=$(mktemp -d)
	ok=1
	case $1 in
	*.py) python3 "$1" "$bin/$2" > "$work.out" 2>&1 || ok=0 ;;
	*.c) run_program "$1" && diff -u "${1%.*}.out" "$work.out" > "$work.diff" || ok=0 ;;
	*) run_script "$1"; diff -u "${1%.*}.out" "$work.out" > "$work.diff" || ok=0 ;;
	esac
	if [ "$ok" = 1 ]; then
		echo "ok $name"
	else
		{ echo "FAIL $name"; cat "$work.diff" 2> /dev/null || cat "$work.out"; } > "$work.msg"
		cat "$work.msg"
	fi
	rm -rf "$work" "$work.out" "$work.diff" "$work.msg"
}

if [ "$1" = one ]; then
	run_one "$2" "$3"
	exit 0
fi

log=$(mktemp)
{
	command -v python3 > /dev/null && printf '%s\n' "$root/tests/edit.py bsh" "$root/tests/bedit.py bedit"
	ls "$root"/tests/bsh/*.bsh "$root"/tests/cmd/*.bsh "$root"/tests/libc/*.c
} | xargs -L 1 -P "${JOBS:-4}" sh "$0" one > "$log"
pass=$(grep -c '^ok ' "$log")
fail=$(grep -c '^FAIL ' "$log")
grep -v '^ok ' "$log"
rm -f "$log"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
