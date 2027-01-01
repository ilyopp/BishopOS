# Users

Accounts live in the usual three files: `/etc/passwd` (names, ids, home, shell), `/etc/group`
and `/etc/shadow` (password hashes, readable by root only). Passwords are hashed with SHA-512 in
the `$6$` format, so these files can be copied to or from other systems.

A fresh Bishop has only `root`, with no password: `login` lets it in and reminds you to run
`passwd`. `su` and `doas` never accept an empty password.

## Commands

| Command | Effect |
|---------|--------|
| `login` | asks a name and a password, then starts the user's shell in their home; 3 s pause after a mistake |
| `passwd [user]` | changes your password (the current one first), or any user's as root |
| `su [-] [-c command] [user]` | becomes another user (root by default) with their password; `-` starts a fresh login shell |
| `doas [-n] [-u user] command` | runs one command as root (or `-u` user) if `/etc/doas.conf` allows it |
| `doas -s` | starts a root shell the same way |
| `useradd [-m] [-G groups] [-s shell] [-d home] [-c comment] [-u uid] name` | creates an account and its own group; `-m` creates the home from `/etc/skel` |
| `userdel [-r] name` | deletes an account; `-r` also deletes the home if the user owns it |
| `usermod [-a] [-G groups] [-s shell] [-d home] [-c comment] [-L] [-U] name` | changes an account; `-G` sets the groups (`-a` adds them), `-L`/`-U` lock and unlock the password |
| `groupadd [-g gid] name`, `groupdel name` | create and delete groups |
| `whoami`, `id [user]` | who you are, with groups |

New accounts start locked: set a password with `passwd name`. The account files are rewritten
whole under a lock (`/etc/.pwd.lock`) and replaced atomically, so a crash never leaves half a file.

## doas

`/etc/doas.conf` must belong to root and be writable by nobody else. Each line is

    permit|deny [nopass] [persist] user|:group [as target] [cmd command]

and the last line that matches decides. The default lets the `wheel` group do everything, asking
the password again only after 5 minutes on the same terminal:

    permit persist :wheel

so `useradd -m -G wheel alice` makes an administrator. The command runs with a clean environment
(`TERM`, `DISPLAY`, `WAYLAND_DISPLAY`, `XAUTHORITY`, `LANG`, `LC_ALL` and `COLORTERM` are kept),
the `PATH` `/bin:/sbin:/usr/bin:/usr/sbin:/var/lib/bpk/bin` and `DOAS_USER` set to the caller.

Any user can run programs, Bishop's and those of the foreign sources (`bpk run` uses a user
namespace); installing or removing packages takes `doas bpk ...`.

## Login screen

When a desktop is installed (`/etc/session` names its command), `login` draws a login screen: the time, the user, the
password and the session, with the state of the Wi-Fi and of the battery. It is part of `login` and draws straight on
the screen (`system/init/ui.h` reads the font and draws the shapes, `system/init/greet.h` lays the page out), so it needs no graphics
driver and works with every desktop. Anywhere else, without
the `font-inter` package, or when the screen cannot be drawn, `login` asks in text.

The mouse and the touchpad work too: click a user, the session to open the list, the arrow to log in, or the two
buttons to restart and power off.

The kernel tells when the charger, the battery or the Wi-Fi changes, and the icons follow at once; a bolt on the battery
means that it is charging.

Short movements follow what you do: the page fades in, a letter pops in, the field shakes on a wrong password, the list
of sessions slides open, and what is under the pointer lights up. Nothing
moves at rest, so nothing is computed. An empty file `/etc/still` turns them off, here and on the lock screen.

| Key | Action |
|---|---|
| Up, Down | Choose the user |
| Tab | Choose the session: every `/usr/share/wayland-sessions/*.desktop`, then `Terminal` |
| Enter | Log in |
| Esc | Empty the password |
| F1 | Text login, also for `root` |
| F2, F3 | Restart, power off |

Accounts from 1000 up whose shell is not `nologin` or `false` are listed. The last user and session are kept in
`/var/lib/login/last`. When the desktop of `/etc/session` is removed, the first one
still installed takes its place. With `/etc/autologin`, the desktop opens by itself once per start; logging out shows the login
screen. The picture is `/usr/share/backgrounds/bishop/backdrop`, or `backdrop-light` with the light theme.

## Sessions

When the `elogind` package is installed (every desktop brings it), `login` tells it who came in, on which screen, and when they
leave. Desktop programs rely on it to know who is at the computer. `loginctl` lists the sessions, `loginctl lock-session ID`
locks one. `login` does this by itself, without PAM. If elogind does not answer within 8 seconds, `login` says so and opens the
session all the same. Without elogind nothing changes: `login` makes `/run/user/UID` as before.
