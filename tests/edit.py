#!/usr/bin/env python3
import fcntl
import os
import pty
import re
import select
import struct
import sys
import tempfile
import termios
import time
from concurrent.futures import ThreadPoolExecutor

BIN = os.path.abspath(sys.argv[1])
UP, DOWN, RIGHT, LEFT = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D"
HOME, END, DEL, BS, TAB, ESC = b"\x1b[H", b"\x1b[F", b"\x1b[3~", b"\x7f", b"\t", b"\x1b"


def ctrl(c):
    return bytes([ord(c) & 0x1F])


class Screen:
    def __init__(self, width, height=200):
        self.w = width
        self.rows = [[" "] * width for _ in range(height)]
        self.r = self.c = 0
        self.wrap = False

    def feed(self, text):
        i = 0
        while i < len(text):
            ch = text[i]
            m = re.match(r"\x1b\[([?\d;]*)([@-~])", text[i:])
            if m:
                i += m.end()
                n = int(m[1]) if m[1].isdigit() else 0
                if m[2] == "A":
                    self.r = max(0, self.r - max(1, n))
                elif m[2] == "C":
                    self.c = min(self.w - 1, self.c + max(1, n))
                elif m[2] == "K":
                    self.rows[self.r][self.c:] = [" "] * (self.w - self.c)
                elif m[2] == "J":
                    self.rows[self.r][self.c:] = [" "] * (self.w - self.c)
                    for row in self.rows[self.r + 1:]:
                        row[:] = [" "] * self.w
                if m[2] in "ACJK":
                    self.wrap = False
                continue
            i += 1
            if ch == "\r":
                self.c = 0
                self.wrap = False
            elif ch == "\n":
                self.r += 1
                self.wrap = False
            elif ch >= " ":
                if self.wrap:
                    self.r += 1
                    self.c = 0
                    self.wrap = False
                self.rows[self.r][self.c] = ch
                if self.c == self.w - 1:
                    self.wrap = True
                else:
                    self.c += 1

    def text(self):
        return "\n".join("".join(r).rstrip() for r in self.rows).rstrip()


def collect(fd, out, seconds, until=None):
    end = time.time() + seconds
    while time.time() < end:
        ready, _, _ = select.select([fd], [], [], min(0.05, seconds))
        if ready:
            try:
                data = os.read(fd, 65536)
            except OSError:
                return
            if not data:
                return
            out.append(data)
        if until and re.search(until + rb" \r\x1b\[3C$", b"".join(out)):
            return


def run(work, keys, width=80, files=None):
    for name, text in (files or {}).items():
        path = os.path.join(work, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if not name.endswith("/"):
            open(path, "w").write(text)
    out = []
    pid, fd = pty.fork()
    if pid == 0:
        fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 24, width, 0, 0))
        os.chdir(work)
        os.execve(BIN, [BIN, "-i"], {"PATH": os.path.dirname(BIN), "HOME": work, "PS1": "@> ", "TERM": "xterm"})
    collect(fd, out, 3, b"@>")
    for k in keys:
        os.write(fd, k)
        collect(fd, out, 1.0 if k.endswith(b"\r") else 0.12, b"@>" if k.endswith(b"\r") else None)
    collect(fd, out, 0.15)
    os.write(fd, ctrl("c"))
    collect(fd, [], 0.15)
    os.write(fd, b"exit\r")
    deadline = time.time() + 5
    while time.time() < deadline and not os.waitpid(pid, os.WNOHANG)[0]:
        collect(fd, [], 0.05)
    else:
        if time.time() >= deadline:
            os.kill(pid, 9)
            os.waitpid(pid, 0)
    os.close(fd)
    screen = Screen(width)
    screen.feed(b"".join(out).decode("utf-8", "replace"))
    return screen



CASES = [
    ("insert in the middle", [b"echo ac >r", LEFT, LEFT, LEFT, LEFT, b"b\r"], "abc\n"),
    ("words and kill", [b"echo one two three", ctrl("w"), ctrl("w"), b"x", ctrl("y"), b" >r\r"], "one xtwo three\n"),
    ("kill to end and yank", [b"echo aa bb >r", ctrl("a"), ESC + b"f", ctrl("k"), ctrl("y"), b"\r"], "aa bb\n"),
    ("utf8", ["echo é€x >r".encode(), LEFT, LEFT, LEFT, LEFT, BS, b"u\r"], "éux\n"),
    ("swap", [b"echo ba >r", LEFT, LEFT, LEFT, LEFT, ctrl("t"), b"\r"], "ab\n"),
    ("swap words", [b"echo one two >r", ESC + b"b", ESC + b"b", ESC + b"t", b"\r"], "two one\n"),
    ("case", [b"echo abc def GHI >r", ctrl("a"), ESC + b"f", ESC + b"c", ESC + b"u", ESC + b"l", b"\r"], "Abc DEF ghi\n"),
    ("undo", [b"echo ab >r", LEFT, LEFT, LEFT, ctrl("u"), ctrl("_"), b"\r"], "ab\n"),
    ("history up", [b"echo first >r\r", b"true\r", UP, UP, BS, BS, BS, b">>r\r"], "first\nfirst\n"),
    ("search", [b"echo needle >r\r", b"true one\r", ctrl("r"), b"need", b"\r", b"cat r >>q; cp q r\r"], "needle\n"),
    ("last argument", [b"true a b\r", b"echo ", ESC + b".", b" >r\r"], "b\n"),
    ("prefix search", [b"echo pa >r\r", b"true x\r", b"echo p", ESC + b"p", END, BS, BS, BS, b">r; echo end >>r\r"], "pa\nend\n"),
    ("recall", [b"echo hello >r\r", b"!e:0 !!:1 bis >r\r"], "hello bis\n"),
    ("paste", [b"\x1b[200~echo a >r\necho b >>r\x1b[201~", b"\r"], "a\nb\n"),
    ("quoted insert", [b"echo -n '", ctrl("v"), b"\t", b"' >r\r"], "\t"),
    ("macro", [b"bind '\"\\C-xm\": \"cho mac\"'\r", b"e", ctrl("x") + b"m", b" >r\r"], "mac\n"),
    ("shell key", [b"bind -x '\"\\C-xs\": READLINE_LINE=\"echo $READLINE_POINT >r\"; READLINE_POINT=4'\r", b"abc", ctrl("x") + b"s", b" k\r"], "k 3\n"),
    ("other function", [b"bind '\"\\C-b\": beginning-of-line'\r", b"cho t >r", ctrl("b"), b"e\r"], "t\n"),
    ("comment", [b"echo no >r", ESC + b"#", b"echo yes >r\r"], "yes\n"),
    ("multi line", [b"for i in 1 2\r", b"do echo $i\r", b"done >r\r", UP, b"2\r", b"cat r2 >>r\r"], "1\n2\n1\n2\n"),
    ("file", [b"cp lon", TAB, b"r\r"], "data\n"),
    ("file with spaces", [b"cp my", TAB, b"r\r"], "spaced\n"),
    ("quoted file", [b"cp \"my", TAB, b"r\r"], "spaced\n"),
    ("directory", [b"cp su", TAB, b"de", TAB, b"r\r"], "deep\n"),
    ("tilde", [b"cp ~/lon", TAB, b"r\r"], "data\n"),
    ("after redirection", [b"cat >r <lon", TAB, b"\r"], "data\n"),
    ("command", [b"ech", TAB, b"cmd >r\r"], "cmd\n"),
    ("variable", [b"longname=v\r", b"echo $longn", TAB, b">r\r"], "v\n"),
    ("variable in braces", [b"longname=v\r", b"echo ${longn", TAB, b" >r\r"], "v\n"),
    ("word list", [b"complete -W 'start stop' svc; svc() { echo $1 >r; }\r", b"svc star", TAB, b"\r"], "start\n"),
    ("function", [b"_f() { COMPREPLY=(\"${COMP_WORDS[1]}-$COMP_CWORD-$2-$3\"); }; complete -F _f echo\r", b"echo a b", TAB, b">r\r"], "a a-2-b-a\n"),
    ("no space", [b"complete -o nospace -W 'key=' echo\r", b"echo k", TAB, b"v >r\r"], "key=v\n"),
    ("cd takes directories", [b"cd s", TAB, b"; pwd >~/r; cd\r", b"sed -i 's,.*/,,' r\r"], "sub\n"),
    ("after a separator", [b"true a=b; echo k >r", ctrl("a"), ESC + b"f", ESC + b"f", RIGHT, TAB, b"\r"], "k\n"),
    ("before a brace", [b"x=1; echo ${x} >r", ESC + b"b", ESC + b"b", LEFT, TAB, ctrl("e"), b"\r"], "1\n"),
    ("file with a newline", [b"touch $'b\\nc'\r", b"ls -d b", TAB, b">r\r"], "b\nc\n"),
    ("menu", [b"bind 'TAB: menu-complete'\r", b"echo l", TAB, TAB, b" >r\r"], "lot\n"),
]
FILES = {"longfile": "data\n", "my file": "spaced\n", "sub/deep": "deep\n", "lot": "", "send": ""}

SCREENS = [
    ("long line", 20, [b"echo 0123456789abcdefghijklmnop", ctrl("a"), RIGHT, b"X", ctrl("e"), b"!"],
     "@> eXcho 0123456789a\nbcdefghijklmnop!"),
    ("exact width", 20, [b"echo 789012345678", LEFT, BS, BS, b"ab"], "@> echo 789012345ab8"),
    ("wrap at the edge", 20, [b"echo 78901234567890", BS, BS, BS, BS, b"Z"], "@> echo 7890123456Z"),
    ("list", 40, [b"ls lo", TAB], "@> ls lo\nlongfile  lot\n@> ls lo"),
    ("wide characters", 20, ["echo 漢字x".encode(), LEFT, BS, b"y"], None),
    ("history over a long line", 20, [b"echo aaaaaaaaaaaaaaaaaaaaaaaaa; clear\r", b"true\r", UP, UP, DOWN], None),
]


def check_case(case):
    name, keys, want = case
    with tempfile.TemporaryDirectory() as work:
        screen = run(work, keys, files=FILES)
        path = os.path.join(work, "r")
        got = open(path).read() if os.path.exists(path) else None
        return name, got == want, f"{got!r}\n{screen.text()}"


def check_screen(case):
    name, width, keys, want = case
    with tempfile.TemporaryDirectory() as work:
        got = run(work, keys, width, FILES).text()
    if name == "wide characters":
        ok = "漢" in got and "字" not in got and "yx" in got.replace(" ", "")
    elif name == "history over a long line":
        ok = got.endswith("@> true\n@> true")
    else:
        ok = got == want
    return name, ok, f"{got!r} instead of {want!r}"


with ThreadPoolExecutor(8) as pool:
    results = list(pool.map(check_case, CASES)) + list(pool.map(check_screen, SCREENS))
bad = [r for r in results if not r[1]]
for name, _, detail in bad:
    print(f"FAIL edit {name}: {detail}")
print(f"edit: {len(results) - len(bad)} passed, {len(bad)} failed")
sys.exit(bool(bad))
