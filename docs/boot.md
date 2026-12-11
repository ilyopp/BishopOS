# Boot

Bishop boots in two stages.

1. `/init` (`init/boot.c`) runs from the initramfs. It mounts the root disk
   read-only on `/newroot`, moves `/dev`, `/proc` and `/sys` onto it, frees the
   initramfs and starts the init program of the disk.
2. `/sbin/init` (`init/init.c`) runs from the disk. It remounts `/` read-write,
   mounts `/tmp`, starts the shell on the console and handles shutdown.

If anything fails before the initramfs is freed, `/init` prints the reason and
starts `/sbin/init` from the initramfs: the whole system then runs from memory.

## Kernel command line

| Option | Default | Meaning |
|---|---|---|
| `root=DEV` | none | Root device: `/dev/vda`, `LABEL=bishop` or `UUID=...` |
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
| `make disk-update` | Replace the programs in `/bin` and `/sbin` of the image, keep everything else |
| `make disk-reset` | Recreate the image from scratch (erases its files) |
| `make run` | Boot in QEMU with the disk |
