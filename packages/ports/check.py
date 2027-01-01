#!/usr/bin/env python3
import glob
import os
import re

APORTS = os.environ.get("APORTS") or os.path.expanduser("~/.cache/bishop/aports")
PORTS = os.path.dirname(os.path.abspath(__file__))
NAMES = {
    "gnumake": "make", "ninja": "samurai", "python": "python3", "python-packaging": "py3-packaging",
    "mpfr": "mpfr4", "mpc": "mpc1", "wlroots": "wlroots0.20",
    "abseil": "abseil-cpp", "lua55": "lua5.5", "python-jinja2": "py3-jinja2", "tomlplusplus": "toml++",
    "python-setuptools": "py3-setuptools", "python-docutils": "py3-docutils", "python-lxml": "py3-lxml", "python-gobject": "py3-gobject3", "python-cairo": "py3-cairo",
    "gtk4": "gtk4.0", "gcr": "gcr4", "libsoup": "libsoup3", "libgweather": "libgweather4", "glycin": "libglycin",
    "vte": "vte3", "gtksourceview": "gtksourceview5", "enchant": "enchant2", "libgdm": "gdm", "libnl": "libnl3",
}
OWN = {"bishop-hyprland", "bishop-sway", "cursor-bishop", "mitre", "desktop-base", "hyprland-plugins", "wallpaper", "linux-headers",
       "desktop-session", "gnome", "pam", "plasma", "unlock", "wifi-menu"}


def key(version):
    return [(1, int(part)) if part.isdigit() else (0, part) for part in re.findall(r"\d+|[a-z]+", version)]


def alpine(name):
    for part in ("main", "community", "testing"):
        path = os.path.join(APORTS, part, name, "APKBUILD")
        if os.path.exists(path):
            with open(path) as file:
                return file.read()
    return None


def main():
    newer, flaws, unknown = [], [], []
    for path in sorted(glob.glob(os.path.join(PORTS, "*", "*", "recipe"))):
        name = os.path.basename(os.path.dirname(path))
        if name in OWN or name == "glib-gir":
            continue
        with open(path) as file:
            ours = re.search(r"^version=(\S+)", file.read(), re.M).group(1)
        text = alpine(NAMES.get(name, name))
        found = text and re.search(r"^pkgver=([\w.]+)", text, re.M)
        if not found:
            unknown.append(name)
            continue
        theirs = found.group(1).replace("_p", ".")
        if key(theirs) > key(ours):
            newer.append("| %s | %s | %s |" % (name, ours, theirs))
        fixed = None
        for line in text.splitlines():
            head = re.match(r"#\s+([\w.]+)-r\d+:", line)
            if head:
                fixed = head.group(1).replace("_p", ".")
            flaw = re.match(r"#\s+- ((?:CVE|GHSA)\S+)", line)
            if flaw and fixed and fixed != "0" and key(fixed) > key(ours):
                flaws.append("| %s | %s | %s | %s |" % (name, ours, fixed, flaw.group(1)))
    if flaws:
        print("## Known flaws to fix first\n\n| Port | Ours | Fixed in | Flaw |\n|---|---|---|---|")
        print("\n".join(flaws) + "\n")
    if newer:
        print("## Newer versions\n\n| Port | Ours | Current |\n|---|---|---|")
        print("\n".join(newer) + "\n")
    if unknown:
        print("Not followed: " + ", ".join(unknown) + "\n")
    if not flaws and not newer:
        print("Every port followed is up to date.")


if __name__ == "__main__":
    main()
