. "$RECIPE/../../common.sh"
tools=
also=

module() {
	source="https://download.qt.io/official_releases/qt/${version%.*}/$version/submodules/$1-everywhere-src-$version.tar.xz $source"
	dir=$1-everywhere-src-$version
	shift
	depends="qt6-qtbase $also"
	makedepends="binutils gcc gnumake linux-headers glibc-dev cmake ninja pkgconf python perl qt6-qtbase-dev $tools"
	devdepends="qt6-qtbase-dev"
	for need; do
		depends="$depends $need"
		makedepends="$makedepends $need-dev"
		devdepends="$devdepends $need-dev"
	done
}

build() {
	enter
	cmake -B build -G Ninja -Wno-dev -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_GENERATE_SBOM=OFF $options
	cmake --build build
}

package() {
	top
	DESTDIR="$PKG" cmake --install build
}

strip_all() {
	rm -rf usr/lib/qt6/sbom usr/share/doc
	find . -type f | while read -r f; do
		[ "$(head -c 4 "$f" | od -An -tx1)" = ' 7f 45 4c 46' ] || continue
		case $f in *.o) ;; *.so*) strip --strip-unneeded "$f" ;; *) strip "$f" ;; esac
	done
	find . -name '*.a' -type f | while read -r f; do strip --strip-debug "$f"; done
}

finish() {
	strip_all
	for f in usr/bin usr/lib/qt6/bin usr/lib/qt6/libexec usr/lib/qt6/mkspecs usr/lib/qt6/modules usr/lib/qt6/metatypes usr/lib/objects-Release usr/lib/qt6/objects-Release; do
		[ -e "$f" ] || continue
		mkdir -p "$PKG.dev/${f%/*}"
		mv "$f" "$PKG.dev/$f"
	done
	find usr -name '*.prl' -type f | while read -r f; do rm "$f"; done
	for f in $keep; do
		mkdir -p "$PKG/${f%/*}"
		mv "$PKG.dev/$f" "$PKG/$f"
	done
}
