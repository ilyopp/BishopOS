# Desktop and sound

## KDE Plasma

    bpk install plasma firefox

Windows, a panel with a menu, and a settings program for everything, as KDE ships it. It comes with
Dolphin (files), Konsole (terminal), Kate (text), Ark (archives), Spectacle (screenshots), the system monitor, `mpv` and
`swayimg`. Everything is compiled by Bishop: no Alpine package, no systemd.

- `Super` opens the menu, `Super+L` locks, `Print` takes a screenshot. System Settings changes all of it.
- The network icon of the panel lists the Wi-Fi networks and joins one (package `wifi-menu`, Bishop's own). It uses the
  same `wifi` command and remembers the same networks.
- Brightness, sleep, restart and shut down need no password for the person at the screen. What changes the system asks
  for one.
- Programs come from `bpk`, not from KDE's store.
- Not there: Bluetooth, printing and KDE's password wallet.

## GNOME

    bpk install gnome firefox

One bar at the top, workspaces and a settings program, as GNOME ships it. It comes with Files, Console, Text Editor,
Settings, `mpv` and `swayimg`. Everything is compiled by Bishop: no Alpine package, no systemd, no GDM.

- `Super` shows the windows and the programs, type to search, `Super+L` locks, `Print` takes a screenshot.
- The menu at the top right lists the Wi-Fi networks and joins one (package `wifi-menu`, Bishop's own, the same as in
  KDE).
- Sleep, restart and shut down need no password for the person at the screen. What changes the system asks for one.
- The language, the time zone and the name of the computer are Bishop's: Settings does not change them.
- Not there: Bluetooth, printing, online accounts, screen recording, GNOME's program store and the search inside the
  files.

## Sway

    bpk install sway firefox           Sway as its makers ship it
    bpk install bishop-sway firefox    the same, plus Bishop's look and shortcuts

`bishop-install` offers both on its "Desktop" line.
Bishop compiles them from their sources.

Every desktop comes first as its makers ship it. What makes it work here is always added, in the package `desktop-base`:
the [login screen](users.md), the keyboard layout of `/etc/keymap`, the language, sound, notifications, USB sticks, the
programs that open files, and the rights to use the sound and the screen. It carries no colours, no wallpaper of the
desktop and no shortcuts, except the volume and brightness keys.

| | Sway | Sway, Bishop style |
|---|---|---|
| Settings | `/etc/sway/config` | `/etc/sway/bishop` |
| Your own copy | `~/.config/sway/config` | `~/.config/sway/bishop`, made by `bishop-sway config` |
| Terminal, programs | Super+Return, Super+D | Super+Return, Super+D |
| Leave | Super+Shift+E | Super+Escape: lock, log out, restart, power off |
| Help | `/etc/sway/config` | Super+F1 |

With both installed, the login screen lets you choose each time. Bishop's additions to the first one are in
`/etc/sway/config.d/50-bishop.conf`; keep the last line of `/etc/sway/config` in your own copy to have them too.

The lock screen is the same in every desktop: the page of the login screen, with the time, then the password as soon as a
key is pressed. KDE and GNOME keep their own way of locking and checking the password; only the page is Bishop's. In the
Bishop style it is swaylock.

## Hyprland

    bpk install hyprland firefox           Hyprland as its makers ship it
    bpk install bishop-hyprland firefox    the same, plus Bishop's look, shortcuts and bar

Tiling windows with animations and rounded corners, compiled by Bishop and set up as its makers ship it. The first start
writes `~/.config/hypr/hyprland.lua`, which is yours. Four things differ from the original file, so that it works here:
the keyboard follows `/etc/keymap`, the terminal is `foot`, files open with `thunar`, and the menu is `fuzzel`.

| Key | Action |
|---|---|
| Super+Q | Terminal |
| Super+R | Programs |
| Super+E | Files |
| Super+C | Close the window |
| Super+M | Leave |
| Super+1 ... 0 | Workspaces, on every keyboard layout |

The Bishop style has the shortcuts of the Sway one (Super+F1 shows them), its colours, and [mitre](mitre.md) as its bar. Its
settings are `/etc/hypr/bishop.lua`; `bishop-hyprland config` makes your own copy, `~/.config/hypr/bishop.lua`. Both can be
installed: the login screen lets you choose.

It needs a graphics card with a working driver.

Plugins: `bpk install hyprland-plugins` brings the compiler and the headers they need, then `hyprpm update` and
`hyprpm add ADDRESS` as in Hyprland's own manual. Without plugins that package is useless, and it is large.

## Dark or light

    theme               which one is in use
    theme light         the light one for you; as root, for the login screen and everyone
    theme dark          back to the dark one

The installer asks for it. It picks Bishop's wallpaper (`dark.png` or `light.png` in
`/usr/share/backgrounds/bishop`) and the matching bar, menus, terminal, windows, login screen and lock screen. It
takes effect at the next login. The system's choice is in `/etc/theme`, yours in `~/.config/theme`, and yours wins.
Only the desktops in Bishop's style and the login and lock screens follow it: a desktop installed as its authors
made it keeps its own colours.

Bishop's style also has its own mouse pointers, the package `cursor-bishop`. `XCURSOR_THEME` and `XCURSOR_SIZE` set
before the session starts choose others.

## Programs made for X11

Older programs that only know X11 open in every desktop through Xwayland, which starts by itself the first time one of
them needs it. They use the graphics card too.

## When a program needs more rights

A window asks for your password when a program wants to do something reserved to administrators. Members of `wheel` give
their own password; for the others it asks for an administrator's. Three mistakes, Cancel or Escape refuse. It is the
package `polkit-ask`, made for Bishop and started with Sway and Hyprland.

## Files

The file manager (`thunar`, Super+E in the Bishop style) has a trash, shows a picture for each image, and lists USB sticks and
external disks as soon as they are plugged in: click one to open it, and use the eject button before
you unplug it. Members of the `video` group may open and eject removable disks without a password.
The computer's own disks stay reserved to administrators (the `wheel` group), who open them from a
terminal.

From a terminal, `udisksctl mount -b /dev/sda1` and `udisksctl unmount -b /dev/sda1` do the same;
the disk appears in `/run/media/NAME`.

### What opens what

A double click opens a picture in swayimg, a film or a song in mpv, a PDF in Firefox, a text in [`bedit`](bedit.md), and extracts
an archive (zip, 7z, rar, tar, iso) next to it. In the Bishop style, a right click on files offers "Extract here", "Compress" (a zip) and, on
a folder, "Open a terminal here". ffmpeg decodes H.264 and most other formats, for Firefox too, with the graphics card
when it can. The list is `/etc/xdg/mimeapps.list`; Thunar's "Open with" keeps your own choice in
`~/.config/mimeapps.list`.

### The system at a glance

From version 0.11.1, `bpk install fastfetch`, then `fastfetch`: the Bishop logo in characters, the computer, and the number of packages `bpk`
installed.

## Language

Everything is in English. Desktop programs follow `/etc/lang`, for those who want another language:

| Command | What it does |
|---|---|
| `language` | the language in use |
| `language list` | every language available |
| `language de_DE` | sets it, from the next login (root) |

Bishop's own commands, menus and login screen are in English. Firefox has its own setting: Settings,
General, Language.

## Sound

`sound` sets the sound cards directly through the kernel:

| Command | What it does |
|---|---|
| `sound` | each card, its volume and whether it is muted |
| `sound 0`…`sound 100` | sets the volume of every card's outputs (and unmutes them) |
| `sound mute`, `unmute`, `toggle` | mutes or unmutes every output |
| `sound restore` | run at start: unmutes the cards and sets the last volume chosen (80% at first) |

Applications play through PipeWire, which a desktop session starts by itself. `devd` gives the sound
devices to the `audio` group; the accounts made by `bishop-install`, and every account when a
desktop is installed, join it (log in again to get the sound).

## Battery, brightness and sleep

| Command | What it does |
|---|---|
| `power` | the batteries, the charger and the brightness of the screen |
| `power brightness 1`…`power brightness 100` | sets the brightness (members of the `video` group) |
| `power suspend` | puts the computer to sleep (root) |

With a desktop, `elogind` watches the lid and the power button: closing the lid locks the screen, the power button turns
the computer off. To choose otherwise, edit `/etc/elogind/logind.conf.d/bishop.conf`, then `service restart elogind`.

Sleep has not been tried on enough computers yet, so the desktops do not offer it. To try it, set `AllowSuspend=yes` in
`/etc/elogind/sleep.conf.d/bishop.conf`, then `service restart elogind`.
