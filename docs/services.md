# Services

`service` starts the programs that run in the background (D-Bus, a login screen, a network
daemon), restarts them when they stop, and starts the chosen ones at boot.

| Command | What it does |
|---|---|
| `service list` | every service known, where it comes from, whether it starts at boot, its state |
| `service start NAME` | starts it, and first the services it needs |
| `service stop NAME` | stops it (TERM, then KILL after 5 seconds) |
| `service restart NAME` | stops it and starts it again |
| `service status NAME` | `running PID`, `stopped`, `restarting` or `failed` |
| `service enable NAME` / `disable NAME` | starts it at boot, or no longer |

The manager itself is `service daemon`, started by the last line of `/etc/rc`. It keeps each
service's output in `/var/log/svc/NAME.log` and its state in `/run/svc/NAME`. A service that stops
is started again, a little later each time; after five quick exits in a row it is left `failed`.

## Where services come from

- `/etc/svc/NAME`: a Bishop service.
- `/etc/init.d/NAME` of a foreign source (`/var/lib/bpk/roots/SOURCE/etc/init.d/NAME`): the
  service a package of that source ships. It runs inside that source's view, like `bpk run`.

Both are read the same way: a shell file that sets `command`, `command_args` and, for programs that
go to the background by themselves, `pidfile`. It may define `depend()` with `need OTHER...`
(started first), `start_pre()` (run just before) or `start()` (used when there is no `command`).
A Bishop service may set `ready=/path`, the file that appears once it answers: the services that need it start at that
moment. Without it they wait 3 seconds. `/etc/conf.d/NAME` is read first when it exists. This is the format of Alpine's service files, so
an Alpine package's service works as it is: when a package has its service file apart (Alpine's
`NAME-openrc`), bpk installs it with the package.

    command=/usr/bin/mydaemon
    command_args="--foreground"
    depend() {
    	need dbus
    }
