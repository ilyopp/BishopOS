project('gdm', 'c', version: '48.0')
gnome = import('gnome')
deps = [dependency('gio-unix-2.0'), dependency('libelogind')]
conf = configuration_data()
conf.set_quoted('DATADIR', get_option('prefix') / get_option('datadir'))
conf.set_quoted('GETTEXT_PACKAGE', 'gdm')
conf.set('ENABLE_WAYLAND_SUPPORT', 1)
configure_file(output: 'config.h', configuration: conf)
manager = gnome.gdbus_codegen('gdm-manager-glue', sources: 'daemon/gdm-manager.xml', namespace: 'Gdm',
  interface_prefix: 'org.gnome.DisplayManager', autocleanup: 'all',
  annotations: [['org.gnome.DisplayManager.Manager', 'org.gtk.GDBus.C.Name', 'Manager']])
client = gnome.gdbus_codegen('gdm-client-glue', sources: 'daemon/gdm-session.xml', namespace: 'Gdm',
  interface_prefix: 'org.gnome.DisplayManager', autocleanup: 'all',
  annotations: [
    ['org.gnome.DisplayManager.UserVerifier', 'org.gtk.GDBus.C.Name', 'UserVerifier'],
    ['org.gnome.DisplayManager.Greeter', 'org.gtk.GDBus.C.Name', 'Greeter'],
    ['org.gnome.DisplayManager.RemoteGreeter', 'org.gtk.GDBus.C.Name', 'RemoteGreeter'],
    ['org.gnome.DisplayManager.Chooser', 'org.gtk.GDBus.C.Name', 'Chooser'],
  ],
  install_header: true, install_dir: get_option('includedir') / 'gdm')
headers = files('libgdm/gdm-client.h', 'libgdm/gdm-sessions.h', 'libgdm/gdm-user-switching.h')
sources = files('libgdm/gdm-client.c', 'libgdm/gdm-sessions.c', 'libgdm/switch.c')
install_headers(headers, subdir: 'gdm')
gdm = library('gdm', sources, manager, client, version: '1.0.0', dependencies: deps,
  include_directories: include_directories('.', 'libgdm'),
  link_args: '-Wl,--version-script,' + meson.current_source_dir() / 'libgdm/libgdm.map', install: true)
gnome.generate_gir(gdm, sources: [headers, sources, client, manager], namespace: 'Gdm', nsversion: '1.0',
  identifier_prefix: 'Gdm', includes: ['GLib-2.0', 'GObject-2.0', 'Gio-2.0'], install: true)
import('pkgconfig').generate(gdm, name: 'GDM Client Library', description: 'Client library for the GNOME lock screen',
  filebase: 'gdm', requires: 'gobject-2.0', subdirs: 'gdm')
install_data('data/org.gnome.login-screen.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0/schemas')
