#!/bin/sh
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${BIN:-$root/build/rootfs/bin}
TESTDATA=$root/tests/data
export TESTDATA
pass=0
fail=0
for t in "$root"/tests/bsh/*.bsh "$root"/tests/cmd/*.bsh; do
	name=$(basename "$t" .bsh)
	work=$(mktemp -d)
	mkdir "$work/w"
	cp "$t" "$work/$name.bsh"
	(cd "$work/w" && env -i TZ=UTC0 PATH="$bin" HOME="$work/w" TESTDATA="$TESTDATA" "$bin/bsh" "../$name.bsh") > "$work.out" 2>&1
	if diff -u "${t%.bsh}.out" "$work.out" > "$work.diff"; then
		pass=$((pass + 1))
	else
		fail=$((fail + 1))
		echo "FAIL $name"
		cat "$work.diff"
	fi
	rm -rf "$work" "$work.out" "$work.diff"
done
for t in "$root"/tests/libc/*.c; do
	name=$(basename "$t" .c)
	work=$(mktemp -d)
	if ${LIBC_CC:-gcc -O0 -w -static -nostdlib -nostdinc -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -no-pie
		-I$root/libc/include $root/build/libc/arch/x86_64/crt0.o} "$t" ${LIBC_LIBS:-$root/out/libc.a -lgcc} -o "$work/t" &&
		"$work/t" > "$work/out" 2>&1 && diff -u "${t%.c}.out" "$work/out" > "$work/diff"; then
		pass=$((pass + 1))
	else
		fail=$((fail + 1))
		echo "FAIL libc/$name"
		cat "$work/diff" 2>/dev/null
	fi
	rm -rf "$work"
done
if command -v python3 > /dev/null; then
	python3 "$root/tests/bedit.py" "$bin/bedit" || fail=$((fail + 1))
	python3 "$root/tests/edit.py" "$bin/bsh" || fail=$((fail + 1))
fi
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
