triplet=x86_64-bishop-linux-gnu
export CC=gcc CXX=g++
export CFLAGS="-O2 -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=2" CXXFLAGS="-O2 -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=2"
export LDFLAGS="-Wl,-O1,--as-needed,-z,relro,-z,now" MAKEFLAGS="-j${JOBS:-$(nproc)}" LC_ALL=C TZ=UTC0
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1767225600}
release=1
split=dev
options=
cmake_options=
with=
dir=

top() {
	if [ -n "$dir" ]; then
		cd "$SRC/$dir"
	else
		set -- "$SRC"/*/
		[ $# = 1 ] || { echo "several directories in the sources: set dir" >&2; return 1; }
		cd "$1"
	fi
}

enter() {
	top
	for p in "$SRC"/*.patch; do
		[ -f "$p" ] && patch -p1 < "$p"
	done
	prepare
}

prepare() { :; }

conf() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --disable-static --build=$triplet "$@"
}

setup() {
	meson setup --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=lib --libexecdir=lib --buildtype=plain \
		--wrap-mode=nodownload -Db_pie=true -Dwerror=false "$@" build
}

build() {
	enter
	if [ -n "$cmake_options" ]; then
		cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=None \
			-DBUILD_SHARED_LIBS=ON $cmake_options
		cmake --build build
	elif [ -f meson.build ] && [ "$with" != configure ]; then
		setup $options
		ninja -C build
	else
		conf $options
		make
	fi
}

package() {
	top
	if [ -f build/build.ninja ]; then
		DESTDIR="$PKG" ninja -C build install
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
		*.so | *.so.*) strip --strip-unneeded "$f" ;;
		*) strip "$f" ;;
		esac
	done
	find . -name '*.a' -type f | while read -r f; do
		[ "$(head -c 7 "$f")" = '!<arch>' ] && strip --strip-debug "$f"
		:
	done
}
