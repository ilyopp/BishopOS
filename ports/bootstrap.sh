#!/bin/sh
set -e
umask 022
export LC_ALL=C TZ=UTC0
unset CFLAGS CXXFLAGS LDFLAGS CPPFLAGS CPATH LIBRARY_PATH C_INCLUDE_PATH PKG_CONFIG_PATH
here=$(cd "$(dirname "$0")" && pwd)
[ $# = 2 ] || { echo "usage: bootstrap.sh work-dir linux-source-dir" >&2; exit 2; }
mkdir -p "$1"
work=$(cd "$1" && pwd)
linux=$(cd "$2" && pwd)
sys=$work/sys
tools=$work/tools
cache=${BPK_SOURCES:-$HOME/.cache/bpk/sources}
host=x86_64-bishop-linux-gnu
build=$(cc -dumpmachine)
jobs=${JOBS:-$(nproc)}
export PATH="$tools/bin:$PATH"
mkdir -p "$sys/usr/lib" "$sys/usr/bin" "$sys/lib64" "$tools" "$work/src" "$work/log" "$work/done" "$cache"

unpack() {
	set -- $(grep "^$1 " "$here/versions")
	file=$cache/$(echo "$3" | cut -c1-16)-${4##*/}
	[ -f "$file" ] || curl -fsSL -o "$file.part" "$4"
	[ -f "$file" ] || mv "$file.part" "$file"
	echo "$3  $file" | sha256sum -c --quiet -
	rm -rf "$work/src/$1"
	mkdir "$work/src/$1"
	tar -xf "$file" -C "$work/src/$1" --strip-components=1
	cd "$work/src/$1"
}

step() {
	[ -e "$work/done/$1" ] && return
	echo "$1"
	"$1" > "$work/log/$1" 2>&1 &
	if ! wait $!; then
		tail -30 "$work/log/$1" >&2
		echo "$1 failed, see $work/log/$1" >&2
		exit 1
	fi
	touch "$work/done/$1"
}

cross_binutils() {
	unpack binutils
	mkdir build && cd build
	../configure --prefix="$tools" --with-sysroot="$sys" --target=$host --disable-nls --disable-gprofng --disable-werror \
		--enable-new-dtags --enable-default-hash-style=gnu
	make -j"$jobs" MAKEINFO=true
	make install MAKEINFO=true
}

gcc_source() {
	unpack gcc
	for lib in gmp mpfr mpc; do
		unpack $lib
		mv "$work/src/$lib" "$work/src/gcc/$lib"
	done
	cd "$work/src/gcc"
	sed -i '/m64=/s/lib64/lib/' gcc/config/i386/t-linux64
}

cross_gcc() {
	gcc_source
	mkdir build && cd build
	../configure --target=$host --prefix="$tools" --with-glibc-version=2.44 --with-sysroot="$sys" --with-newlib \
		--without-headers --enable-default-pie --enable-default-ssp --disable-nls --disable-shared --disable-multilib \
		--disable-threads --disable-libatomic --disable-libgomp --disable-libquadmath --disable-libssp --disable-libvtv \
		--disable-libstdcxx --enable-languages=c,c++
	make -j"$jobs" MAKEINFO=true
	make install MAKEINFO=true
	cd ..
	cat gcc/limitx.h gcc/glimits.h gcc/limity.h > "$("$tools/bin/$host-gcc" -print-libgcc-file-name | xargs dirname)/include/limits.h"
}

linux_headers() {
	make -C "$linux" ARCH=x86 INSTALL_HDR_PATH="$sys/usr" headers_install
	[ -f "$sys/usr/include/asm/errno.h" ]
}

target_glibc() {
	unpack glibc
	mkdir build && cd build
	echo rootsbindir=/usr/bin > configparms
	../configure --prefix=/usr --host=$host --build="$build" --disable-nscd --disable-werror --enable-kernel=5.10 \
		--enable-stack-protector=strong libc_cv_slibdir=/usr/lib
	make -j"$jobs"
	make DESTDIR="$sys" install
	ln -sfn ../usr/lib/ld-linux-x86-64.so.2 "$sys/lib64/ld-linux-x86-64.so.2"
	sed '/RTLDLIST=/s@/usr@@g' -i "$sys/usr/bin/ldd"
	echo 'int main(void) { return 0; }' > "$work/t.c"
	"$host-gcc" "$work/t.c" -o "$work/t"
	readelf -l "$work/t" | grep 'ld-linux-x86-64.so.2'
}

target_libstdcxx() {
	cd "$work/src/gcc"
	rm -rf build-cxx
	mkdir build-cxx && cd build-cxx
	../libstdc++-v3/configure --host=$host --build="$build" --prefix=/usr --disable-multilib --disable-nls \
		--disable-libstdcxx-pch --with-gxx-include-dir="/$host/include/c++/16.2.0"
	make -j"$jobs"
	make DESTDIR="$sys" install
	mkdir -p "$tools/$host/include"
	[ ! -d "$sys/$host" ] || cp -a "$sys/$host/include/." "$tools/$host/include/"
	rm -rf "$sys/$host"
	rm -f "$sys/usr/lib/libstdc++.la" "$sys/usr/lib/libstdc++fs.la" "$sys/usr/lib/libsupc++.la" "$sys/usr/lib/libstdc++exp.la"
}

target_binutils() {
	unpack binutils
	sed '6031s/$add_dir//' -i ltmain.sh
	mkdir build && cd build
	../configure --prefix=/usr --host=$host --build="$build" --disable-nls --enable-shared --disable-gprofng --disable-werror \
		--enable-64-bit-bfd --enable-new-dtags --enable-default-hash-style=gnu
	make -j"$jobs" MAKEINFO=true
	make DESTDIR="$sys" install MAKEINFO=true
	rm -f "$sys"/usr/lib/lib*.la
}

target_gcc() {
	gcc_source
	sed '/thread_header =/s/@.*@/gthr-posix.h/' -i libgcc/Makefile.in libstdc++-v3/include/Makefile.in
	mkdir build && cd build
	../configure --prefix=/usr --host=$host --target=$host --build="$build" LDFLAGS_FOR_TARGET=-L"$PWD/$host/libgcc" \
		--with-build-sysroot="$sys" --enable-default-pie --enable-default-ssp --disable-nls --disable-multilib \
		--disable-libatomic --disable-libgomp --disable-libquadmath --disable-libsanitizer --disable-libssp --disable-libvtv \
		--enable-languages=c,c++
	make -j"$jobs" MAKEINFO=true
	make DESTDIR="$sys" install MAKEINFO=true
}

target_make() {
	unpack make
	./configure --prefix=/usr --host=$host --build="$build" --disable-nls --without-guile
	make -j"$jobs"
	make DESTDIR="$sys" install-exec
}

for s in cross_binutils cross_gcc linux_headers target_glibc target_libstdcxx target_binutils target_gcc target_make; do
	step $s
done
