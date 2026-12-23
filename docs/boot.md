# Boot

Bishop boots in two stages.

1. `/init` (`init/boot.c`) runs from the initramfs. It mounts the root disk
   read-only on `/newroot`, moves `/dev`, `/proc` and `/sys` onto it, frees the
   initramfs and starts the init program of the disk.
2. `/sbin/init` (`init/init.c`) runs from the disk. It remounts `/` read-write,
   mounts `/tmp` and `/run`, starts `login` on the console (the shell if there is no `login`)
   and handles shutdown.

If anything fails before the initramfs is freed, `/init` prints the reason and
starts `/sbin/init` from the initramfs: the whole system then runs from memory.

## Kernel command line

| Option | Default | Meaning |
|---|---|---|
| `root=DEV` | none | Root device: `/dev/vda`, `LABEL=bishop`, `LABEL=first,second` (the first label found wins) or `UUID=...` |
| `rootfstype=TYPE` | `ext4` | Filesystem of the root device |
| `ro` / `rw` | `ro` then `rw` | The last one wins. With `ro`, `/` stays read-only |
| `rootwait` | 5 s | Wait for the root device forever |
| `rootwait=N` | 5 s | Wait N seconds for the root device |
| `init=PATH` | `/sbin/init` | Program started from the root disk |
| `rescue` | off | Skip the disk and run from memory |
| `hostname=NAME` | `bishop` | Host name |
| `NAME=VALUE` | | Any other variable is passed to the shell environment, e.g. `PATH=/bin` |

Arguments after `--` are ignored.

## Shutdown

`poweroff`, `reboot` and the signals they send to process 1:

| Command | Signal | Action |
|---|---|---|
| `poweroff` | `SIGUSR2` | power off |
| `reboot` | `SIGTERM` | reboot |
| `kill -USR1 1` | `SIGUSR1` | halt |
| Ctrl-Alt-Del | `SIGINT` | reboot |

Process 1 then sends `SIGTERM`, `SIGHUP` and `SIGCONT` to every process, waits
up to 2 s, sends `SIGKILL`, flushes the disks, unmounts everything, remounts `/`
read-only and stops the machine. `poweroff -f` and `reboot -f` skip all of this.

If the shell exits, process 1 starts a new one, after 1 s if it exited within
its first second.

## Disk image

| Target | Action |
|---|---|
| `make disk` | Create `out/disk.img` (ext4, 256 MB, label `bishop`) if it does not exist |
| `make disk-update` | Replace the programs in `/bin`, `/sbin` and `/usr` of the image, keep everything else |
| `make disk-reset` | Recreate the image from scratch (erases its files) |
| `make run` | Boot in QEMU with the disk |
| `make usb` | Build `out/bishop-usb.img`, a disk that boots on a real PC |
| `make iso` | Build `out/bishop.iso`, the live system: the ISO filesystem labelled `BISHOP_LIVE`, read only, under a memory overlay |
| `make desktop-iso` | The same with the packages of Sway and Firefox in `/desktop`, so that `bishop-install` can install the desktop without a network: `out/bishop-desktop.iso`. They come from the repository of [ports](packages.md), `~/.cache/bishop/repo` or `BISHOP_REPO` |
| `make dist` | Test, build the ISOs and the stick, start them in QEMU, gather the packages of the base and of the desktop, and sign: nothing leaves the computer |
| `make release` | Publish on GitHub what `make dist` prepared from the same commit |

## Real hardware

`make usb` builds a second kernel in `build/linux-usb` with the initramfs and
the command line `quiet loglevel=3 root=LABEL=BISHOP_LIVE,bishop-usb,bishop rootwait` built in (`loglevel=3` keeps
firmware complaints off the screen; `dmesg` still has them). The console takes the screen over only when
something is written to it, so the picture drawn by the boot menu stays up. `/init` draws the same one, the dark
wallpaper of `branding/wallpaper.c` in grey levels (`/backdrop`, `EFI/bishop/backdrop` for the menu), scaled to
the screen, and `init` clears the screen before the first login. The stick's root is labelled
`bishop-usb` and a disk installed by `bishop-install` is labelled `bishop`. The menu entries of the stick and the
ISO (`boot/live.cfg`) name only their own labels: an inside disk answers before a USB stick, so the kernel's
default would start the installed system instead. The image has a GPT
partition table, an EFI system partition holding that kernel as
`EFI/BOOT/BOOTX64.EFI` (written by `tools/mkfat.py`, no root rights needed),
and the root partition copied from `out/disk.img`. Write it to a USB stick:

    dd if=out/bishop-usb.img of=/dev/sdX bs=4M conv=fsync

The firmware must boot in UEFI mode with Secure Boot off. `bishop-install` then puts Bishop on a disk of the
computer: see [install.md](install.md). The kernel's own command line is a default: arguments
from a boot entry come after it and win. `init` starts `login` on every console the kernel
uses (the screen and a serial port, for example).

Built-in drivers: SATA (AHCI, PIIX), NVMe, USB (xHCI, EHCI, OHCI, mass storage,
UAS, HID keyboards), Intel e1000, e1000e and igb, Realtek r8169, virtio, PS/2
keyboards, and the console on the EFI framebuffer (simpledrm) or VGA text.

## Boot loader

`boot/` holds bishop-boot, the loader shown before the kernel. One menu (`boot/menu.c`) runs on two firmwares:

- UEFI: `boot/efi.c`, built into `bishop-boot.efi` (`EFI/BOOT/BOOTX64.EFI` on sticks, `EFI/bishop/bishop-boot.efi` on
  installed disks). It also lists the other systems of the firmware boot order, and puts "UEFI firmware settings"
  at the bottom.
- BIOS: `boot/mbr.S` in the first sector, and `boot/bios.S` with `boot/bios.c` in the free sectors after the
  partition table. It finds the EFI system partition (GPT or MBR type `ef`), reads it (FAT16 or FAT32), and starts
  the same kernel through the Linux 16-bit boot protocol. `bishop-boot bios DISK` writes both parts.

`bishop-boot setup` moves a system installed before the menu existed onto it: it writes `boot.cfg` from the
options of the current boot entry and points the firmware entry "Bishop" at the menu. It does nothing once
`boot.cfg` exists. The kernel package runs it after an install (`/usr/lib/bpk/post/linux`: bpk runs
`/usr/lib/bpk/post/NAME` after installing the package NAME), and `/etc/rc` runs it at start when the menu is
missing, for systems upgraded by an older bpk.

The menu reads `EFI/bishop/boot.cfg` on the EFI system partition:

    timeout 3
    title Bishop OS
    options root=UUID=...
    title Bishop OS (safe mode)
    options root=UUID=... loglevel=7 nomodeset

`kernel PATH` changes the kernel of an entry (default `\EFI\bishop\kernel.efi`). The bottom line says which
firmware started the computer: UEFI or BIOS.

`safe mode` leaves the graphics card's own driver out, keeps the picture the firmware set up and shows the kernel's
messages: for a screen that stays black or a start that stops.

## Kernel

`kernel/bishop.config` is merged on top of `tinyconfig`. Everything is built
in, there are no modules. Besides the drivers above it enables what programs
built for other distributions expect: SMP, futex, epoll, eventfd, signalfd,
timerfd, inotify, fanotify, io_uring, rseq, POSIX timers and message queues,
System V IPC, seccomp, sysctl, ptys, 32-bit system calls; user, mount, PID,
IPC, UTS and network namespaces, cgroups, OverlayFS, FAT, ISO 9660, FUSE,
squashfs; IPv6, nftables, TUN and veth; stack protector, KASLR and hardened
usercopy. `tests/libc/kernel.c` checks each of them.

`tools/qrun.py` takes `QRUN_DEVICES` (disks and network card), `QRUN_ROOT`,
`QRUN_EXTRA` (more QEMU options, such as `-bios` with OVMF) and `QRUN_BOOT=disk`
(boot from the disk instead of `-kernel`).
