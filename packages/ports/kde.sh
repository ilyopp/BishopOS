. "$RECIPE/../../common.sh"
from=frameworks
also=
post=
tools=

needs() {
	depends="qt6-qtbase $also"
	makedepends="binutils gcc gnumake linux-headers glibc-dev cmake ninja pkgconf python perl gettext wayland wayland-protocols extra-cmake-modules qt6-qtbase-dev qt6-qttools-dev $tools"
	devdepends="qt6-qtbase-dev"
	for need; do
		depends="$depends $need"
		makedepends="$makedepends $need-dev"
		devdepends="$devdepends $need-dev"
	done
	case $from in
	frameworks) source="https://download.kde.org/stable/frameworks/${version%.*}/$name-$version.tar.xz $source" ;;
	plasma) source="https://download.kde.org/stable/plasma/$version/$name-$version.tar.xz $source" ;;
	apps) source="https://download.kde.org/stable/release-service/$version/src/$name-$version.tar.xz $source" ;;
	esac
}

build() {
	enter
	CXXFLAGS="$CXXFLAGS -DNDEBUG" cmake -B build -G Ninja -Wno-dev -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr \
		-DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_LIBEXECDIR=lib -DKDE_INSTALL_LIBEXECDIR=lib -DKDE_INSTALL_USE_QT_SYS_PATHS=ON \
		-DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF -DBUILD_QCH=OFF -DBUILD_DOC=OFF -DBUILD_PYTHON_BINDINGS=OFF \
		-DCMAKE_DISABLE_FIND_PACKAGE_KF6DocTools=ON $options
	cmake --build build
}

package() {
	top
	DESTDIR="$PKG" cmake --install build
	rm -rf "$PKG/usr/lib/systemd" "$PKG/usr/share/wayland-sessions" "$PKG/usr/share/doc" "$PKG/usr/share/zsh" "$PKG/usr/share/qlogging-categories6"
	if [ -n "$post" ]; then
		mkdir -p "$PKG/usr/lib/bpk/post"
		echo "$post" > "$PKG/usr/lib/bpk/post/$name"
	fi
}
