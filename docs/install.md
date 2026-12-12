# Installing Bishop

`make usb` builds `out/bishop-usb.img`. Write it to a USB stick, start the computer from it in
UEFI mode (Secure Boot off), log in as `root` and run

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
