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
The same goes for the `set -o` options `ignoreeof`, `keyword`, `monitor`, `nolog`, `notify`, `onecmd`, `privileged`,
`emacs` and `vi`.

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
- `BASH_SOURCE` holds the file of each running function or sourced script, innermost first, next to `FUNCNAME`. `[ "${BASH_SOURCE[0]}" = "$0" ]` tells a script it was run directly.
- `export -f name` gives a function to child shells. `local -` restores the options when the function ends.

## Traps

`trap` takes signals and `EXIT`, `ERR`, `DEBUG` and `RETURN`. `ERR` follows functions and subshells only with
`set -E`, `DEBUG` and `RETURN` only with `set -T`.

## Menus and helpers

`select x in a b c; do ...; done` prints a numbered menu with the prompt `PS3`. `coproc name { ...; }` runs a
command beside the shell, linked by `${name[0]}` (read), `${name[1]}` (write) and `name_PID`.

## Line editing

Arrows, `Home`, `End`, `Ctrl-A/E/K/U/W/Y/T/L`, `Alt-B/F/D/U/L/C`, `Ctrl-_` to undo, `Ctrl-R` to search the history,
`Alt-P` or `PageUp` for the previous line that starts the same, `Alt-.` for the last argument of the previous
line, `Ctrl-X Ctrl-E` to open the line in `$EDITOR`. Pasted text is never run before `Enter`.

`bind` changes the keys, in the shell or in `~/.inputrc` (else `/etc/inputrc`):

```
bind '"\C-g": kill-whole-line'
bind '"\C-xs": "sudo "'
bind -x '"\C-xl": ls'
bind 'set completion-ignore-case on'
```

`bind -l` lists the functions and `bind -p` the current keys. There is no `vi` editing mode.

## Completion

`Tab` completes commands, files, `$variables`, `~users` and the usual arguments of builtins. `complete` adds rules
for a command, `compgen` prints what a rule gives, `compopt` adjusts the rule from inside a function:

```
complete -W 'start stop restart' service
complete -F _my_function -o nospace mycommand
```

Unknown `-o` names are ignored.

## History

`!!`, `!42`, `!-2`, `!text`, `!?text?`, `^old^new^`, with words (`!$`, `!^`, `!*`, `!!:2-4`) and modifiers
(`:h :t :r :e :p :q :x :s/a/b/ :gs/a/b/ :&`). `fc -l` lists, `fc` edits then runs, `fc -s a=b` runs again.
`HISTSIZE`, `HISTFILESIZE`, `HISTFILE`, `HISTCONTROL`, `HISTIGNORE` and `HISTTIMEFORMAT` apply. Each shell adds
its own lines at the end of the file, so several terminals do not erase each other. `set +o histexpand` turns
`!` off.

## Prompt

`PS1` is `\u@\h:\w\$ ` by default. `PS1`, `PS2` and `PS4` accept `\u \h \w \W \$ \t \A \d \D{format} \j \! \# \e \n \[ \]` and then `$variables` and
`$(commands)`. `PROMPT_COMMAND` runs before each prompt and `PS0` shows after the line is read.

## Startup files

A login shell reads `/etc/profile` then `~/.profile`; an interactive shell reads `/etc/bshrc` then `~/.bshrc`.
History is kept in `~/.bsh_history`.
