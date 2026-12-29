# Devices

`devd` tells programs which devices the computer has and when one comes or goes. It is started by
`/etc/rc`, before the services.

At start it reads every device under `/sys/devices`, then it listens to the kernel. For each device
it writes what programs built on libudev expect (libinput, Xorg, KWin, Hyprland, elogind, SDDM):

- `/run/udev/data/ID`: the device's properties, such as `ID_INPUT_KEYBOARD=1` or `ID_INPUT_MOUSE=1`
  for input devices, worked out from their capabilities;
- `/run/udev/tags/TAG/ID`: `seat` for what belongs to a seat (keyboards, mice, graphics cards),
  `master-of-seat` for graphics cards, `uaccess` for devices the person at the seat may use;
- a message on the netlink group programs listen to, so they see a device plugged in at once.

The device nodes themselves are made by the kernel (`devtmpfs`).

Device nodes also get their owner here: `audio` has the sound cards; `video` has the screens, the
cameras, the game controllers and the brightness of the backlight; `dialout` has USB serial ports and
`lp` USB printers. Everyone may use the render nodes of graphics cards, `/dev/fuse`, `/dev/kvm`,
`/dev/net/tun` and `/dev/ntsync`.

Disks carry their model, serial number and file system (`ID_FS_TYPE`, `ID_FS_LABEL`, `ID_FS_UUID`),
which is what `udisks2` needs to offer them in a file manager.

## Hardware the kernel knows

| Part | Drivers |
|---|---|
| Disks | NVMe, SATA, USB sticks and disks, eMMC, SD card readers (SDHCI and Realtek), Intel VMD |
| Graphics | AMD (`amdgpu`, `radeon`), Intel (`i915`, `xe`), NVIDIA (`nouveau` only), virtual machines |
| Wi-Fi | Intel, Realtek (`rtw88`, `rtw89`), MediaTek, Qualcomm Atheros, Broadcom |
| Ethernet | Intel (`e1000e`, `igc`), Realtek, Broadcom |
| Input | USB, PS/2, Bluetooth, laptop touchpads on I2C (AMD and Intel) and PS/2 (Synaptics, ALPS, Elantech, Sentelic) |
| Sound | HD Audio and USB. Not yet: recent Intel laptops that need Sound Open Firmware |

A driver in this list is built into the kernel; it does not mean that every model was tried on a real computer.
When the screen stays black, choose `safe mode` in the boot menu.
