# Installing Bishop

`make iso` builds `out/bishop.iso`, which starts from a DVD, a virtual machine or a USB stick written
with `dd`; Bishop then runs from memory, and nothing is kept after a restart. `make usb` builds
`out/bishop-usb.img`, a stick that keeps its changes. Releases on GitHub carry both, with a signed
`SHA256SUMS` (`bpk verify SHA256SUMS` checks it on Bishop). Write one to a USB stick, start the computer from it in
UEFI mode (Secure Boot off): the stick opens a `root` session by itself. Run

    bishop-install

It opens a menu: move with the arrows, Enter changes a setting, and each line shows its current value.
Nothing is written to a disk before **Install**, which shows everything once more and waits for `yes`.

| Setting | Choices |
|---|---|
| Keyboard layout | every layout of `/usr/share/keymaps`, searchable; applied at once |
| Disk | every disk with its size and model; the stick itself is refused |
| Partitions | whole disk (EFI 512 MiB + system); whole disk with `/home` on its own partition; whole disk with partitions of your own (`efi:300 swap:4096 root:40960 home:rest`); the free space only, next to another system, sharing its EFI partition |
| Swap | none, a file, or a partition; the size starts at the memory size, 8 GiB at most |
| Computer name | |
| Root account | a password, or no root login at all (then one user must be an administrator) |
| Users | any number; administrators join `wheel` and use `doas` |
| Time zone | region, then city, searchable |
| Network | DHCP; a fixed address with gateway and DNS (`/etc/network.conf`, `/etc/resolv.conf`); or join a Wi-Fi network now |
| Packages | the base system always; bedit, make, tcc, bishop-src and firmware can be left out; more names can be added: Bishop packages from the stick, or `alpine/NAME`, `arch/NAME`, `debian/NAME` downloaded from their mirrors when the network is up |
| Desktops | none, or one or several of KDE Plasma, GNOME, Sway and Hyprland (Enter adds or removes one, the login screen lets you choose), from the stick when its `/desktop` folder carries them, else downloaded during the installation, see [desktop](desktop.md) |
| Theme | dark or light: the wallpaper, the login and lock screens, and the desktops in Bishop's style, see [desktop](desktop.md#dark-or-light) |
| Boot | a Bishop entry in the firmware boot menu or not; extra kernel options |
| Login | a user logged in by itself at start (`/etc/autologin`); a message after login (`/etc/motd`) |

**Save these choices to a file** writes them, passwords as hashes only, so the same install can be
done again: `bishop-install -c FILE`.

The packages come from the stick (`/var/cache/bpk`) and are copied to the new system, so
`bpk install` works there without a network. Then the installer:

1. makes the partitions (`disk gpt`, or `disk add` for the free space), and formats them (`mkfs`, `mkswap`);
2. installs the packages with `bpk`, the kernel included (package `linux`, which puts it in
   `/boot/efi/EFI/bishop/kernel.efi`, next to the boot menu `bishop.efi`, so `bpk upgrade` updates it);
3. writes `/etc/fstab` by UUID, swap included, `/etc/hostname`, `/etc/keymap`, the `/etc/localtime`
   link, the network files and the Wi-Fi networks known on the stick;
4. writes the passwords to `/etc/shadow` and creates the users;
5. copies the kernel to `EFI/BOOT/BOOTX64.EFI` (what a firmware starts when it has no entry for
   Bishop) unless another system already put a file there, and adds a boot entry named Bishop that
   passes `root=UUID=...` to the kernel (`efiboot`). This comes last, so a disk whose install
   stopped half way never starts.

When a step fails, the installer unmounts what it mounted and shows the end of
`/tmp/bishop-install.log`.

No boot loader is involved: the firmware starts the kernel directly, and the kernel carries its
own small initramfs. Nothing is copied from the internet.

## On a real computer

1. Write the image to a USB stick of 1 GB or more (everything on it is erased; check the name
   of the stick with `lsblk` first):

       sudo dd if=out/bishop-usb.img of=/dev/sdX bs=4M conv=fsync status=progress

2. In the firmware setup of the computer (often F2, Del or F10 at power on): boot in UEFI mode,
   turn Secure Boot off, and set the storage mode to AHCI rather than RAID or Intel RST, which
   hides NVMe disks from Linux.
3. Start from the stick (often F12, F11 or Esc opens the boot menu): you are `root` right away.
4. If there is no cable, join a Wi-Fi network first (`wifi connect NAME`): it is not needed to
   install, but the installed system will know it.
5. Run `bishop-install`, then restart without the stick.

If something is missing, `dmesg | grep -i -e firmware -e error` names the driver or file at
fault. The screen uses the display the firmware set up (no graphics driver yet), the keyboard
follows `/etc/keymap`, and the clock is read as UTC.

## BIOS computers

The stick, the ISO and installed disks start on UEFI and on older BIOS computers. When the installer runs on a
BIOS computer, or erases a whole disk, it also writes the BIOS boot code (`bishop-boot bios DISK`).

## Keyboard

The layout follows the firmware language (`PlatformLang`), or `keymap=NAME` on the kernel line, and is `us`
otherwise; `keymap NAME` changes it, `keymap guess` shows what was found. The installer starts from the same guess.

## Reset

`bishop-reset` puts Bishop back as it was after the install: the packages added since (Bishop, Debian, Arch,
Alpine, AUR) are removed, the system is put back from `/var/cache/bpk`, the settings in `/etc` go back to their
first values, the users added are removed, then the computer restarts. The files in `/home`, the computer name,
the keyboard and the saved networks stay; `bishop-reset --all` erases them too.

## Tools

| Command | Effect |
|---------|--------|
| `disk` | lists disks and partitions with their size, model and name |
| `disk gpt DEV [esp-MiB]` | erases DEV and writes a GPT table: an EFI partition and a Bishop partition |
| `mkfs -t ext4\|vfat [-L label] DEV` | formats a partition and prints its UUID |
| `efiboot` | lists the EFI boot entries in the order the firmware tries them |
| `efiboot add DISK PART PATH LABEL [ARGS]` | makes PATH of partition PART start first, with ARGS for the kernel |
| `mount SOURCE DIR` | mounts a disk or a stick; the file system is found by itself (`-t` names it), and what cannot be written is mounted read only |
| `mount -a` | mounts what `/etc/fstab` lists (`/etc/rc` runs it at boot); sources may be `UUID=` or `LABEL=` |
| `chroot DIR [command]` | runs a command with DIR as `/` |
| `keymap [name]` | lists the keyboard layouts, or switches the console to one (`/etc/rc` reads `/etc/keymap`) |
| `ln -sf /usr/share/zoneinfo/Europe/Paris /etc/localtime` | changes the time zone (`TZ=America/New_York` for one program); the clock of the computer stays in UTC |
| `hostname [name]` | shows or sets the name of the computer (`/etc/rc` reads `/etc/hostname`) |

`mkfs` makes ext4 with a journal, extents, directory hashing and lazy inode tables: the kernel
zeroes the inode tables in the background after the first mount, so formatting a large disk
takes seconds. The result passes `e2fsck -f` at every size from 8 MiB to 2 TiB.

## Testing in QEMU

    cp /usr/share/edk2/x64/OVMF_VARS.4m.fd vars.fd
    truncate -s 3G target.img
    QRUN_BOOT=disk \
    QRUN_DEVICES="-drive file=out/bishop-usb.img,if=virtio,format=raw -drive file=target.img,if=virtio,format=raw" \
    QRUN_EXTRA="-drive if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd -drive if=pflash,format=raw,file=vars.fd" \
    python3 tools/qrun.py script.txt

then boot `target.img` alone with the same `vars.fd`, which keeps the boot entry.

## Wi-Fi

    wifi                      lists the networks in range with numbers: type one, then the password
    wifi status               the network in use and the address
    wifi list                 the networks in range, one per line, for scripts
    wifi connect "My network" the same without the list, for scripts
    wifi forget "My network"
    wifi off

When a new network refuses the password or does not answer, `wifi` says so and does not keep it.
A saved network is joined again without asking the password. An ordinary user can run `wifi` too:
it goes through `doas`. With a desktop installed, the users of the machine need no password for it, so that the bar can join a
network; to ask for it again, change
`permit nopass :video cmd wifi` to `permit persist :wheel cmd wifi` in `/etc/doas.conf`.

`wifi connect` saves the network in `/etc/wifi.conf` (readable by root only; it keeps the key
derived from the password, not the password) and starts a small background process that stays
connected, reconnects to the strongest saved network after a loss, renews the keys when the
access point asks and runs `dhcp` on the card. `/etc/rc` starts it at boot when
`/etc/wifi.conf` exists, and `bishop-install` copies the networks known on the stick to the
installed system.

Bishop handles WPA2-Personal and open networks itself, over the kernel's nl80211 interface;
WPA3-only, enterprise and WEP networks are listed with the reason they cannot be joined yet.

The kernel has the drivers of common cards: Intel, Realtek (rtw88, rtw89, rtl8xxxu),
MediaTek (mt7921, mt7922, mt7925 and older USB keys), Qualcomm Atheros (ath9k to ath12k) and
Broadcom (brcmfmac). Most of them need a firmware file from their maker: the `firmware` package
holds the files those drivers ask for, taken from the build machine's `/usr/lib/firmware`, and
`init` restarts the network cards once the system disk is mounted, so that drivers which looked
for their firmware too early find it.

In QEMU the kernel of `make run` has two simulated radios (`wlan0`, `wlan1`): a test access
point can run on `wlan1`, for example with hostapd from Alpine (`bpk install alpine/hostapd`).

## Automatic login and boot message

`login` opens a session without asking anything when `/etc/autologin` holds a user name (the file
must belong to root and be writable by root only), and prints `/etc/motd` after any login. The stick
has both, with `root` and a line about `bishop-install`; an installed disk has neither, so it asks for
the password. Put your name in `/etc/autologin` or a message in `/etc/motd` to have them too.
