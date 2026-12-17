#!/usr/bin/env python3
"""Boot the Bishop image in QEMU and type the commands of a script into its shell.

Each line of the script is sent once the shell prompt is back. A line "@N"
lets the next command run for up to N seconds instead of the default 60.
A line starting with "?" answers a question: the next line is sent as soon
as a prompt ending in ": " shows up. The boot logs in as root, with the
password QRUN_PASSWORD if one is asked.
"""
import os
import shlex
import re
import select
import subprocess
import sys
import time

PROMPT = re.compile(rb"[\w.-]+:[^\n]*[#$] (\x1b\[K|\r(\x1b\[\d+C)?)?$")


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: qrun.py commands.txt")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    lines = open(sys.argv[1]).read().splitlines()
    qemu = subprocess.Popen(
        ["qemu-system-x86_64", "-accel", "kvm", "-accel", "tcg", "-cpu", "max", "-m", "512M", "-smp", "2", "-nographic", "-no-reboot",
         *([] if os.environ.get("QRUN_BOOT") == "disk" else ["-kernel", "out/bzImage", "-initrd", "out/initramfs.cpio"]),
         *shlex.split(os.environ.get("QRUN_DEVICES", "-drive file=out/disk.img,if=virtio,format=raw "
                                                      "-nic user,model=virtio-net-pci")),
         *shlex.split(os.environ.get("QRUN_EXTRA", "")),
         *([] if os.environ.get("QRUN_BOOT") == "disk" else
           ["-append", "console=ttyS0 quiet root=%s rootfstype=ext4" % os.environ.get("QRUN_ROOT", "/dev/vda")])],
        cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    buf = b""

    def wait(limit, ask=False, boot=False):
        nonlocal buf
        end = time.time() + limit
        while time.time() < end:
            if b"\n" in buf and PROMPT.search(buf[-200:]):
                return True
            if ask and buf.endswith(b": ") and not select.select([qemu.stdout], [], [], 0.5)[0]:
                return True
            if boot and buf.endswith(b" login: "):
                qemu.stdin.write(os.environ.get("QRUN_USER", "root").encode() + b"\n")
                qemu.stdin.flush()
                buf = b""
            if boot and buf.endswith(b"Password: ") and os.environ.get("QRUN_PASSWORD"):
                qemu.stdin.write(os.environ["QRUN_PASSWORD"].encode() + b"\n")
                qemu.stdin.flush()
                buf = b""
            r, _, _ = select.select([qemu.stdout], [], [], 0.2)
            if r:
                chunk = os.read(qemu.stdout.fileno(), 65536)
                if not chunk:
                    return False
                sys.stdout.buffer.write(chunk)
                sys.stdout.flush()
                buf += chunk
        return False

    try:
        wait(120, boot=True)
        limit = 60
        for line in lines:
            if line.startswith("@"):
                head, _, line = line[1:].partition(" ")
                limit = int(head)
                if not line:
                    continue
            ask = line.startswith("?")
            line = line[ask:]
            buf = b""
            qemu.stdin.write(line.encode() + b"\n")
            qemu.stdin.flush()
            if not wait(limit, ask):
                break
            limit = 60
        out, _ = qemu.communicate(timeout=30)
        sys.stdout.buffer.write(out or b"")
    except (subprocess.TimeoutExpired, BrokenPipeError):
        pass
    finally:
        if qemu.poll() is None:
            qemu.terminate()
            qemu.wait()


main()
