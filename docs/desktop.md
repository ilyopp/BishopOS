# Desktop and sound

## A desktop in one command

    bishop-desktop kde
    bishop-desktop hyprland

installs the desktop from Alpine with everything around it: the SDDM login screen, elogind (seats
and sessions), graphics (Mesa), PipeWire for the sound of every application, fonts, icons and
wallpapers. It gives the desktop Bishop's keyboard layout (`/etc/keymap`), enables `elogind` and
`sddm` (see [services](services.md)), and the login screen opens at the next start, or at once with
`service start sddm`. `bishop-desktop keyboard` gives the desktop Bishop's layout again after a
change.

These desktops need a network, a user and 12 GiB for the system. Bishop compiles none of them yet: they come after Sway.

The first Hyprland session writes `~/.config/hypr/hyprland.conf` from Hyprland's own example, with
Bishop's keyboard layout, number keys that work on every layout, `wofi` as the menu (Super+R),
`kitty` as the terminal (Super+Q), `thunar` for files (Super+E) and `waybar`. The file is yours
afterwards.

USB sticks and disks appear in the file manager through `udisks2`. Bluetooth runs as the `bluetooth`
service, with KDE's own settings panel or `blueman-manager` under Hyprland.

The desktop runs from the `alpine` source like any foreign program (see [packages](packages.md)):
it sees Bishop's accounts, devices ([devices](devices.md)), `/run` and `/home`.

## Bishop's own desktop

    bpk install bishop-sway firefox

installs, from version 0.11, the desktop Bishop compiles and sets up itself. `bishop-install` offers it on its "Desktop"
line, without a network when the stick carries it (`make desktop-iso`). It has Sway, a terminal, a launcher, sound, the lock screen,
notifications and a file manager. It opens after the [login screen](users.md). The lock screen (Super+L) is swaylock with
its drawing replaced by the page of the login screen: the time, then the password as soon as a key is pressed. Super+F1 lists its
shortcuts and `bishop-sway config` gives you your own copy of the settings.

The file manager (Super+E) has a trash, shows a picture for each image, and lists USB sticks and
external disks as soon as they are plugged in: click one to open it, and use the eject button before
you unplug it. Members of the `video` group may open and eject removable disks without a password.
The computer's own disks stay reserved to administrators (the `wheel` group), who open them from a
terminal.

From a terminal, `udisksctl mount -b /dev/sda1` and `udisksctl unmount -b /dev/sda1` do the same;
the disk appears in `/run/media/NAME`.

### Files

A double click opens a picture in swayimg, a film or a song in mpv, a PDF in Firefox, a text in [`bedit`](bedit.md), and extracts
an archive (zip, 7z, rar, tar, iso) next to it. A right click on files offers "Extract here", "Compress" (a zip) and, on
a folder, "Open a terminal here". ffmpeg decodes H.264 and most other formats, for Firefox too, with the graphics card
when it can. The list is `/etc/xdg/bishop/mimeapps.list`; Thunar's "Open with" keeps your own choice in
`~/.config/mimeapps.list`.

### The system at a glance

From the version after 0.11, `bpk install fastfetch`, then `fastfetch`: the Bishop logo in characters, the computer, and the number of packages `bpk`
installed.

## Language

Desktop programs follow `/etc/lang`. It is chosen from the keyboard layout when the desktop is
installed (a French keyboard gives French), and changed with `language`:

| Command | What it does |
|---|---|
| `language` | the language in use |
| `language list` | every language available |
| `language fr_FR` | sets it, from the next login (root) |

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

With a desktop, closing the lid or pressing the power button is handled by elogind.
