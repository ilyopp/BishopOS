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
