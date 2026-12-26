# mitre

The bar of the Bishop desktops: workspaces, title of the window, network, sound, battery, clock, and whatever you add. It is
one small C program, and everything it shows is written in Lua, the ready-made parts too.

    bpk install mitre
    mitre                  the bar, with your settings or the ones of the system
    mitre -c file.lua      the bar with that file

It works on Sway, Hyprland and any Wayland desktop that has layer-shell; workspaces and titles need Sway or Hyprland.

## Settings

`~/.config/mitre/mitre.lua` is read first, then `mitre/mitre.lua` in each directory of `XDG_CONFIG_DIRS`. Saving the file is
enough: the bar changes at once. A mistake in it shows in red in the bar, with its line, until it is repaired.

    bar {
        position = "top",
        height = 28,
        color = "#0d0e0fcc",
        left = { workspaces() },
        center = { title() },
        right = { network(), volume(), battery(), clock("%d/%m  %H:%M") },
    }

`bar` can be called several times, for a bar at the top and another at the bottom, or one for each screen.

| Bar | Meaning |
|---|---|
| `position` | `"top"` or `"bottom"` |
| `height`, `margin`, `radius` | in pixels; a margin and a radius make it float |
| `color`, `text` | of the bar and of the words: `#rgb`, `#rrggbb` or `#rrggbbaa` |
| `font` | such as `"Inter 10"` |
| `padding`, `spacing` | at both ends, and between items |
| `outputs` | only on these screens: `{ "eDP-1" }` |
| `left`, `center`, `right` | the items |

## Ready-made items

| Item | Shows | Mouse |
|---|---|---|
| `workspaces { all = true }` | the workspaces of the screen, or all of them | click: go there |
| `title { most = 60 }` | the title of the window | |
| `clock("%H:%M")` | the date and time, in the language of the system | |
| `volume()` | the sound | click: mute, wheel: louder or quieter |
| `battery { low = "#ff0000" }` | the battery, and its charge | |
| `network()` | the Wi-Fi network with its strength, cable, or nothing | click: the networks in range, to join one |
| `command("uname -r", 60)` | the first line of a command, run again every 60 seconds | |

Each takes a table with any setting of the next section, which replaces its own: `battery { color = "#a2bad3", font = "sans 9" }`.
`workspaces` also takes `active` and `urgent`, tables for those states, and `label`, a function that names a workspace.

## Panels

An item with a `panel` opens it below on a click. Another click, or a click elsewhere, closes it.

    {
        text = "session",
        panel = panel({
            entry { text = "Lock", click = "swaylock -f" },
            entry { text = "Power off", click = "doas -n poweroff" },
        }, { width = 190 }),
    }

The table `look` holds the colours they use: `ink`, `faint`, `panel`, `border`, `hover`, `active`, `on_active`.

`panel(items, options)` and `entry(item, options)` give a ready-made look, which the options replace. The items are those of
the next section, one under the other; `items` can be a function, for a list that changes while the panel is open.

| Panel | Meaning |
|---|---|
| `items` | the lines, or a function that returns them |
| `width`, `row` | least width, height of a line; an item can have its own `height` |
| `color`, `border`, `radius`, `padding`, `spacing` | the look |
| `open` | a function called when it opens |

A click on a line closes the panel, unless the line has `keep = true`. `networks(options, rows)` is the panel of `network()`.

## Your own items

An item is a table, or just some text.

    {
        text = function() return "load " .. (read("/proc/loadavg") or ""):match("%S+") end,
        every = 5,
        color = "#a6c4a2",
        hover = { background = "#303338" },
        radius = 6, inset = 4,
        click = "foot -e htop",
    }

| Item | Meaning |
|---|---|
| `text` | what to write; nothing hides the item |
| `every` | seconds between two looks |
| `color`, `background`, `font` | the look |
| `padding`, `min`, `radius`, `inset` | inside space, least width, corners, space above and below the background |
| `hover` | `color` and `background` under the pointer |
| `click` | a command, or `function(button, screen)`: 1 left, 2 middle, 3 right |
| `scroll` | a command, or `function(way, screen)`: 1 up, -1 down |
| `panel` | what opens on a click, see above |
| `draw`, `width`, `gap` | a picture of that width before the text, drawn by `function(canvas, width, height, hover)` |
| `items` | a function that returns a list of items |

Every setting of an item can be a function too: it gets the name of the screen.

The canvas draws in pixels from its top left corner: `canvas:fill(color, x, y, w, h, radius)`,
`canvas:frame(color, thickness, x, y, w, h, radius)`, `canvas:line(color, thickness, x1, y1, x2, y2, ...)`,
`canvas:shape(color, x1, y1, ...)`, `canvas:ring(color, thickness, x, y, radius, from, to)` with angles from the top, and
`canvas:text(color, x, y, text, font)`.

| Function | Does |
|---|---|
| `run(command)` | starts a command |
| `capture(command, call)` | gives everything it writes to `call`, once finished; stopped after 30 seconds |
| `watch(command, call)` | gives each line as it comes |
| `listen(name, call)` | the same, from a pipe named `name` in `XDG_RUNTIME_DIR` |
| `after(seconds, call)`, `every(seconds, call)` | once later, or again and again |
| `read(file)`, `list(directory)`, `json(text)` | a small file, the names in a directory, a decoded text |
| `ask(socket, text)`, `attach(socket, call, text)` | one question to a Unix socket, or a lasting conversation |
| `refresh()` | draws again now |
| `desktop` | `list` of workspaces, `title`, and `go(workspace)` |
| `power()`, `links()` | the batteries, and the network in use |

`run`, `capture`, `watch`, `listen`, `attach` and `after` work in the settings, a timer or a click, not inside `text` or `draw`,
which run at each drawing.

The settings are a program: they can run anything you can. Only use files you trust. The ready-made items are in
`/usr/share/mitre/library.lua`, written with these same functions.
