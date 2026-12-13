# Installing Bishop

`make usb` builds `out/bishop-usb.img`. Write it to a USB stick, start the computer from it in
UEFI mode (Secure Boot off): the stick opens a `root` session by itself. Run

    bishop-install

It lists the disks, asks which one to use and makes you type its name a second time, because the
whole disk is erased. Then it asks a name for the computer, a keyboard layout, a time zone and a name for your user, and:

1. writes a GPT partition table: a 256 MiB EFI partition and one Bishop partition (`disk gpt`);
2. formats them, FAT32 and ext4 (`mkfs`);
3. installs every package from the stick with `bpk`, the kernel included (package `linux`, which
   puts it in `/boot/efi/EFI/bishop/bishop.efi`, so `bpk upgrade` updates it);
4. writes `/etc/fstab`, `/etc/hostname`, `/etc/keymap` and the `/etc/localtime` link;
5. asks the password of root and of your user, who joins the `wheel` group;
6. copies the kernel to `EFI/BOOT/BOOTX64.EFI` (what a
   firmware starts when it has no entry for Bishop) and adds a boot entry named Bishop that
   passes `root=UUID=...` to the kernel (`efiboot`). This comes last, so a disk whose install
   stopped half way never starts.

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

## Tools

| Command | Effect |
|---------|--------|
| `disk` | lists disks and partitions with their size, model and name |
| `disk gpt DEV [esp-MiB]` | erases DEV and writes a GPT table: an EFI partition and a Bishop partition |
| `mkfs -t ext4\|vfat [-L label] DEV` | formats a partition and prints its UUID |
| `efiboot` | lists the EFI boot entries in the order the firmware tries them |
| `efiboot add DISK PART PATH LABEL [ARGS]` | makes PATH of partition PART start first, with ARGS for the kernel |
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

    wifi                      lists the networks in range
    wifi connect "My network" asks the password, joins and remembers the network
    wifi forget "My network"
    wifi off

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
