. "$RECIPE/../../common.sh"
also=
tools=

needs() {
	depends="glib $also"
	makedepends="binutils gcc gnumake linux-headers glibc-dev meson ninja pkgconf python gettext glib glib-dev glib-gir-dev $tools"
	devdepends="glib-dev"
	for need; do
		depends="$depends $need"
		makedepends="$makedepends $need-dev"
		devdepends="$devdepends $need-dev"
	done
}

package() {
	top
	if [ -f build/build.ninja ]; then
		DESTDIR="$PKG" ninja -C build install
	else
		make DESTDIR="$PKG" install
	fi
	rm -rf "$PKG/usr/lib/systemd" "$PKG/usr/share/installed-tests" "$PKG/usr/lib/installed-tests" "$PKG/usr/share/help" "$PKG/usr/share/wayland-sessions" "$PKG/usr/share/xsessions"
	post=
	[ -d "$PKG/usr/share/glib-2.0/schemas" ] && post="glib-compile-schemas /usr/share/glib-2.0/schemas\n"
	[ -d "$PKG/usr/lib/gio/modules" ] && post="${post}gio-querymodules /usr/lib/gio/modules\n"
	[ -z "$post" ] && return
	mkdir -p "$PKG/usr/lib/bpk/post"
	printf "$post" > "$PKG/usr/lib/bpk/post/$name"
}
