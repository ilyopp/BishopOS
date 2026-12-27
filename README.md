<p align="center"><img src="branding/bishop.png" alt="Bishop OS" width="160"></p>

<h1 align="center">Bishop OS</h1>

A small Linux system where everything above the kernel is made here: the C library, the shell (`bsh`),
the commands, the package manager (`bpk`), the editor (`bedit`) and `init`. It aims to be homemade, fast,
stable, light, and free to customize. `tcc` compiles C on the system itself.

## Build and try

    make            # kernel and initramfs
    make test       # the test suite
    make run        # starts Bishop in QEMU
    make usb        # out/bishop-usb.img, to write to a USB stick and install on a PC
    make iso        # out/bishop.iso, the live system for a DVD, a virtual machine or a stick

## Desktop

`bpk install sway firefox`, or the "Desktop" line of the installer: Sway as its makers ship it, made to work here. `bishop-sway`
adds Bishop's look and shortcuts for those who want them. `hyprland` and `bishop-hyprland` work the same way, the latter with
[mitre](docs/mitre.md), Bishop's own bar. All of it is compiled here from its sources ([ports/](ports)); Firefox is Mozilla's
own build. `bpk install plasma firefox` brings KDE Plasma and `bpk install gnome firefox` brings GNOME, both compiled here too.
See [docs/desktop.md](docs/desktop.md).

See [docs/install.md](docs/install.md) to install it, [docs/boot.md](docs/boot.md) for how it starts and
[docs/packages.md](docs/packages.md) for `bpk`, its repositories and updates.

## Updates

Installed systems update with `bpk upgrade`, from the signed packages published in
[bishop-packages](https://github.com/ilyopp/bishop-packages).

## Licenses

- Bishop's own code (everything not listed below): MIT, see [LICENSE](LICENSE).
- `tcc/`: the Tiny C Compiler, GNU LGPL 2.1, see [tcc/COPYING](tcc/COPYING).
- The kernel is Linux, GNU GPL 2, taken unchanged from kernel.org (the version is `KVER` in the
  Makefile) and built with [kernel/bishop.config](kernel/bishop.config).
- The desktop (KDE, GNOME, Sway, Mesa, GTK, ffmpeg, mpv and what they need) is other people's free software under their own licenses;
  each recipe in `ports/` names its source.
- The `firmware` package carries files from linux-firmware under their makers' licenses, installed with
  them in `/usr/share/licenses/firmware`.
