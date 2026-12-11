#!/usr/bin/env python3
import fcntl
import os
import pty
import select
import struct
import sys
import tempfile
import termios
import time

BIN = os.path.abspath(sys.argv[1])
UP, DOWN, RIGHT, LEFT = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D"
HOME, END, DEL, BS = b"\x1b[H", b"\x1b[F", b"\x1b[3~", b"\x7f"


def ctrl(c):
    return bytes([ord(c) & 0x1F])


def drain(fd, seconds):
    end = time.time() + seconds
    while True:
        left = end - time.time()
        if left <= 0:
            return
        ready, _, _ = select.select([fd], [], [], left)
        if not ready:
            return
        try:
            if not os.read(fd, 65536):
                return
        except OSError:
            return


def run(cwd, args, keys):
    pid, fd = pty.fork()
    if pid == 0:
        fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
        os.chdir(cwd)
        os.execv(BIN, [BIN] + args)
    drain(fd, 0.3)
    for k in keys:
        if k is None:
            drain(fd, 0.3)
            continue
        os.write(fd, k)
        drain(fd, 0.08)
    deadline = time.time() + 5
    while time.time() < deadline:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            os.close(fd)
            return os.waitstatus_to_exitcode(status)
        drain(fd, 0.05)
    os.kill(pid, 9)
    os.waitpid(pid, 0)
    os.close(fd)
    return None


CASES = [
    ("new file", None, [b"hello", b"\r", b"world", ctrl("o"), b"\r", ctrl("x")], "hello\nworld\n"),
    ("cut and paste", "a\nb\nc\n", [ctrl("k"), DOWN, ctrl("u"), ctrl("x"), b"y"], "b\na\nc\n"),
    ("multi cut", "1\n2\n3\n4\n", [ctrl("k"), ctrl("k"), DOWN, ctrl("u"), ctrl("x"), b"y"], "3\n1\n2\n4\n"),
    ("search", "one\ntwo\nthree\n", [ctrl("w"), b"thr", b"\r", b"X", ctrl("x"), b"y"], "one\ntwo\nXthree\n"),
    ("utf8 backspace and join", "a\u00e9\nb\n", [END, BS, DEL, ctrl("x"), b"y"], "ab\n"),
    ("go to line", "1\n2\n3\n4\n5\n", [ctrl("_"), b"4", b"\r", b"x", ctrl("x"), b"y"], "1\n2\n3\nx4\n5\n"),
    ("discard changes", "keep\n", [b"zzz", ctrl("x"), b"n"], "keep\n"),
    ("backspace joins lines", "ab\ncd\n", [DOWN, BS, ctrl("x"), b"y"], "abcd\n"),
    ("enter splits line", "abcd\n", [RIGHT, RIGHT, b"\r", ctrl("x"), b"y"], "ab\ncd\n"),
    ("column memory", "abcdef\nx\nabcdef\n", [END, DOWN, DOWN, b"Z", ctrl("x"), b"y"], "abcdef\nx\nabcdefZ\n"),
    ("tab and home", "b\n", [b"\t", HOME, b"a", ctrl("x"), b"y"], "a\tb\n"),
    ("cancel exit", "x\n", [b"y", ctrl("x"), ctrl("c"), ctrl("x"), b"y"], "yx\n"),
]


def special(name, check):
    with tempfile.TemporaryDirectory() as work:
        try:
            ok = check(work)
        except Exception as e:
            ok = False
            print(f"FAIL bedit {name}: {e}")
        if not ok:
            print(f"FAIL bedit {name}")
        return ok


def only_newline(work):
    p = os.path.join(work, "f")
    open(p, "w").write("\n")
    return run(work, ["f"], [ctrl("o"), b"\r", ctrl("x")]) == 0 and open(p).read() == "\n"


def empty_file(work):
    p = os.path.join(work, "f")
    open(p, "w").close()
    return run(work, ["f"], [b"\r", BS, ctrl("o"), b"\r", ctrl("x")]) == 0 and open(p).read() == ""


def hard_link(work):
    p, q = os.path.join(work, "f"), os.path.join(work, "g")
    open(p, "w").write("a\n")
    os.link(p, q)
    return run(work, ["f"], [b"b", ctrl("x"), b"y"]) == 0 and open(q).read() == "ba\n"


def symlink_kept(work):
    p, q = os.path.join(work, "real"), os.path.join(work, "f")
    open(p, "w").write("a\n")
    os.symlink("real", q)
    ok = run(work, ["f"], [b"b", ctrl("x"), b"y"]) == 0
    return ok and os.path.islink(q) and open(p).read() == "ba\n"


def big_file(work):
    p = os.path.join(work, "f")
    text = "".join(f"line {i}\n" for i in range(20000))
    open(p, "w").write(text)
    return run(work, ["f"], [b"#", ctrl("x"), b"y"]) == 0 and open(p).read() == "#" + text


def readonly_dir(work):
    if os.geteuid() == 0:
        return True
    d = os.path.join(work, "ro")
    os.mkdir(d)
    p = os.path.join(d, "f")
    open(p, "w").write("keep\n")
    os.chmod(d, 0o500)
    try:
        code = run(d, ["f"], [b"x", ctrl("o"), b"\r", ctrl("x"), b"n"])
        return code == 0 and open(p).read() == "keep\n" and os.listdir(d) == ["f"]
    finally:
        os.chmod(d, 0o700)


def stale_tmp_kept(work):
    p, t = os.path.join(work, "f"), os.path.join(work, "f.bedit-tmp")
    open(p, "w").write("a\n")
    open(t, "w").write("other\n")
    code = run(work, ["f"], [b"x", ctrl("o"), b"\r", ctrl("x"), b"n"])
    return code == 0 and open(t).read() == "other\n" and open(p).read() == "a\n"


def truncated_escape(work):
    p = os.path.join(work, "f")
    open(p, "w").write("ab\n")
    keys = [b"\x1b[1;5C", b"\x1b[", None, b"Z", ctrl("x"), b"y"]
    return run(work, ["f"], keys) == 0 and open(p).read() == "Zab\n"


SPECIAL = [
    ("file with only a newline", only_newline),
    ("empty file stays empty", empty_file),
    ("hard link preserved", hard_link),
    ("symlink preserved", symlink_kept),
    ("file larger than 64 KiB", big_file),
    ("unwritable directory", readonly_dir),
    ("existing temp file untouched", stale_tmp_kept),
    ("truncated escape sequences", truncated_escape),
]


def main():
    passed = failed = 0
    for name, check in SPECIAL:
        if special(name, check):
            passed += 1
        else:
            failed += 1
    for name, initial, keys, expected in CASES:
        with tempfile.TemporaryDirectory() as work:
            path = os.path.join(work, "f")
            if initial is not None:
                with open(path, "w") as f:
                    f.write(initial)
                os.chmod(path, 0o600)
            code = run(work, ["f"], keys)
            got = open(path).read() if os.path.exists(path) else None
            leftovers = [n for n in os.listdir(work) if n.endswith(".bedit-tmp")]
            mode_ok = initial is None or (os.stat(path).st_mode & 0o777) == 0o600
            if code == 0 and got == expected and not leftovers and mode_ok:
                passed += 1
            else:
                failed += 1
                print(f"FAIL bedit {name}: exit={code} got={got!r} expected={expected!r} tmp={leftovers} mode_ok={mode_ok}")
    print(f"bedit: {passed} passed, {failed} failed")
    return failed == 0


sys.exit(0 if main() else 1)
