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
The same goes for the `set -o` options `hashall`, `histexpand`, `history`, `ignoreeof`, `keyword`, `monitor`,
`nolog`, `notify`, `onecmd`, `physical`, `privileged`, `emacs` and `vi`.

## Traps

`trap` takes signals and `EXIT`, `ERR`, `DEBUG` and `RETURN`. `ERR` follows functions and subshells only with
`set -E`, `DEBUG` and `RETURN` only with `set -T`.

## Startup files

A login shell reads `/etc/profile` then `~/.profile`; an interactive shell reads `/etc/bshrc` then `~/.bshrc`.
History is kept in `~/.bsh_history`.
