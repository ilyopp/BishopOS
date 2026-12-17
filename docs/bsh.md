# bsh, the Bishop shell

`bsh` is the shell of Bishop: one small static binary, also installed as `/bin/sh`. It runs interactive
sessions, boot scripts and everyday shell scripts. `help` lists its builtin commands.

## Options

`set -o` lists the `set` options and `shopt` the others. Both accept `-o name` / `-O name` on the command
line.

| `shopt` option | Effect |
|---|---|
| `extglob` | `?(a\|b)` `*(…)` `+(…)` `@(…)` `!(…)` patterns; always on at the right of `==` in `[[ ]]` |
| `globstar` | `**` goes down into every directory |
| `nullglob`, `failglob` | a pattern without match gives nothing, or is an error |
| `dotglob`, `nocaseglob`, `nocasematch` | hidden files, case-insensitive files, case-insensitive `case` and `[[ ]]` |
| `lastpipe` | the last command of a pipeline runs in the shell itself |
| `inherit_errexit` | `set -e` also applies inside `$(…)` |
| `patsub_replacement` | `&` in `${x/pattern/text}` is the matched text (on by default) |
| `expand_aliases` | aliases, on by default only in an interactive shell |
| `autocd` | a directory name alone changes to it (interactive) |
| `execfail`, `shift_verbose`, `sourcepath`, `xpg_echo` | details of `exec`, `shift`, `.` and `echo` |

The other names that `shopt` lists are accepted so that existing startup files work, but change nothing.
The same goes for the `set -o` options `histexpand`, `history`, `ignoreeof`, `keyword`, `monitor`, `nolog`,
`notify`, `onecmd`, `privileged`, `emacs` and `vi`.

## Builtins worth knowing

- `cd` follows the path as typed, links included; `cd -P` or `set -o physical` uses the real one. `pushd`,
  `popd` and `dirs` keep a stack of directories, also reachable as `~1`, `~-0` and `${DIRSTACK[@]}`.
- `mapfile` (or `readarray`) reads lines into an array, with `-d -n -O -s -t -u -C -c`.
- `time` measures a whole pipeline; `TIMEFORMAT` sets the output (`%R %U %S %P`, `%3lR`), `time -p` is the
  portable form. `command time` runs the external program.
- `exec {fd}>file` picks a free descriptor and stores its number in `fd`; `exec {fd}>&-` closes it.
  `4>&3-` moves a descriptor.
- `wait -n` returns at the first job that ends, `-p name` stores its process id. `disown` forgets a job.
- `hash` shows the remembered paths of commands; a path that vanished is looked up again.
- `enable -n name` hides a builtin, `builtin name` calls it past a function, `caller` tells who called.
- `export -f name` gives a function to child shells. `local -` restores the options when the function ends.

## Traps

`trap` takes signals and `EXIT`, `ERR`, `DEBUG` and `RETURN`. `ERR` follows functions and subshells only with
`set -E`, `DEBUG` and `RETURN` only with `set -T`.

## Startup files

A login shell reads `/etc/profile` then `~/.profile`; an interactive shell reads `/etc/bshrc` then `~/.bshrc`.
History is kept in `~/.bsh_history`.
