triplet=x86_64-bishop-linux-gnu
export CC=gcc CXX=g++
export CFLAGS="-O2 -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=2" CXXFLAGS="-O2 -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=2"
export LDFLAGS="-Wl,-O1,--as-needed,-z,relro,-z,now" MAKEFLAGS="-j${JOBS:-$(nproc)}" LC_ALL=C TZ=UTC0
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1767225600}
release=1
split=dev
options=
dir=

enter() {
	cd "$SRC/${dir:-$name-$version}"
	for p in "$SRC"/*.patch; do
		[ -f "$p" ] && patch -p1 < "$p"
	done
	:
}

conf() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --disable-static --build=$triplet "$@"
}

setup() {
	meson setup --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=lib --libexecdir=lib --buildtype=plain \
		--wrap-mode=nodownload -Db_pie=true "$@" build
}

build() {
	enter
	if [ -f meson.build ]; then
		setup $options
		ninja -C build
	else
		conf $options
		make
	fi
}

package() {
	cd "$SRC/${dir:-$name-$version}"
	if [ -f build/build.ninja ]; then
		DESTDIR=$PKG ninja -C build install
	else
		make DESTDIR="$PKG" install
	fi
}

finish() {
	rm -rf usr/share/doc usr/share/info usr/share/man usr/share/gtk-doc
	find . -name '*.la' -type f | while read -r f; do rm "$f"; done
	find . -type f | while read -r f; do
		case $(head -c 4 "$f" | od -An -tx1) in
		' 7f 45 4c 46') ;;
		*) continue ;;
		esac
		case $f in
		*.o) ;;
		*.a) strip --strip-debug "$f" ;;
		*.so | *.so.*) strip --strip-unneeded "$f" ;;
		*) strip "$f" ;;
		esac
	done
	find . -name '*.a' -type f | while read -r f; do strip --strip-debug "$f"; done
}
