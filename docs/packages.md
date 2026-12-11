# Packages

Bishop installs, upgrades and removes software with `bpk`. A package is a tar archive (`.bpk`) built from a
recipe; installed packages are recorded in `/var/lib/bpk`.

## Commands

| Command | Effect |
|---------|--------|
| `bpk build [-o dir] recipe-dir` | runs the recipe and writes `name-version-release.bpk` |
| `bpk index dir` | writes `dir/INDEX`, the list of packages a repository offers |
| `bpk install name...` | installs packages from the repositories, dependencies first |
| `bpk install file.bpk...` | installs package files directly |
| `bpk upgrade` | moves every installed package to the newest version in the repositories |
| `bpk remove name...` | removes packages, refusing if another package depends on them |
| `bpk list` | installed packages |
| `bpk search [word]` | packages offered by the repositories |
| `bpk info name...` | version, description, dependencies, size |
| `bpk files name...` | files installed by a package |
| `bpk owner path...` | package that installed a file |
| `bpk check [name...]` | compares installed files with their recorded SHA-256, type, mode and link target |

Options, before the command: `-r root` works on another root directory (used to assemble the disk image),
`-R dir` adds a repository, `-f` overrides conflict and dependency checks or reinstalls the same version,
`-v` reports successful checks.

## Recipes

A recipe is a `recipe` file in its own directory, read by `sh`:

```
name=hello
version=1.0
release=1
desc="Says hello"
depends="libc"
makedepends="tcc make"
backup="etc/hello.conf"
source="hello.c hello.conf"
sha256sums="<sum of hello.c> SKIP"

build() {
	cc -o hello hello.c
}

package() {
	mkdir -p "$PKG/usr/bin" "$PKG/etc"
	cp hello "$PKG/usr/bin/hello"
	cp hello.conf "$PKG/etc/hello.conf"
}
```

- Sources are files next to the recipe or absolute paths. Each is checked against `sha256sums` (`SKIP` skips
  the check). Files ending in `.tar` are extracted into `$SRC`, others are copied there.
- `build` and `package` run in `$SRC`. Everything placed under `$PKG` becomes the package.
- `backup` lists configuration files. If the installed copy was changed, an upgrade keeps it and writes the
  new one next to it as `.bpknew`; a removal keeps it as `.bpksave`.
- `name` uses `a-z 0-9 + _ . -`, `version` uses letters, digits and `+ _ . ~`, `release` is a number.
- `SOURCE_DATE_EPOCH`, when set, fixes the time stored in the archive so two builds give the same bytes.

Versions compare segment by segment, numbers numerically: `1.9 < 1.10`, `1.0~rc1 < 1.0 < 1.0a`.

## Package format

An uncompressed tar archive, files owned by root, holding:

- `.PKGINFO`: `key = value` lines (name, version, release, desc, depends, makedepends, backup, size);
- `.MANIFEST`: one line per entry, tab separated: type (`f`, `d`, `l`), octal mode, SHA-256 or link target,
  path;
- the files, relative to `/`.

A repository is a directory of packages and its `INDEX` (name, version, release, SHA-256 of the archive,
file, dependencies, description, tab separated). Repositories are listed in `/etc/bpk.conf` as
`repo /path` lines.

## How an installation stays safe

1. The archive is checked against the repository index, then extracted by `tar` into
   `/var/lib/bpk/tmp`, on the same filesystem as the target.
2. Every file is compared with the manifest (type, SHA-256, link target), and every path must stay inside
   the root.
3. Conflicts are refused: a file owned by another package, an unowned file in the way, a directory where a
   file should go. Missing dependencies are refused too.
4. A journal (`/var/lib/bpk/journal`) records the operation, then each file is renamed into place. A rename
   replaces a file in one step, so a running program keeps its old copy and never sees a half-written file.
5. Files the new version no longer ships are removed, the database entry is rewritten atomically, the
   journal is deleted.

Only one `install`, `remove` or `upgrade` runs at a time (a lock on `/var/lib/bpk/lock`); file data is
flushed to disk before anything is moved into place.
If the machine stops in the middle, the next `bpk` command finishes the interrupted installation from the
journal, at the next install, remove or upgrade. After replacing `/sbin/init` on a running Bishop system, `bpk` sends `SIGHUP` to process 1: init
restarts itself on the new binary and keeps its shell, so `/` can still be remounted read-only at shutdown.

## Bishop's own packages

| Package | Content |
|---------|---------|
| `filesystem` | directory layout, `/etc/bpk.conf`, `/etc/os-release` |
| `libc` | `/usr/include`, `/usr/lib/libc.a`, start files |
| `bsh` | `/bin/bsh`, `/bin/sh` |
| `utils` | every command in `cmd/` except make, bpk and bedit |
| `make`, `bpk`, `bedit`, `init` | one program each |
| `tcc` | `/usr/bin/tcc`, `/usr/bin/cc`, `/usr/lib/tcc` |
| `bishop-src` | `/usr/src/bishop`: sources, tests and recipes |

The version of all of them is `recipes/VERSION`. On the host, `make packages` builds them from the gcc
build into `out/packages`, and the disk image is assembled with `bpk -r` from those packages, with a copy
of the repository in `/var/cache/bpk`. `make disk-update` refreshes programs in an existing image without
touching its package database, so `bpk check` reports them as modified until `make disk-reset`. Inside Bishop:

```
cd /usr/src/bishop/recipes
sh build-all.sh /tmp/pk        # builds everything with tcc, then the packages and their index
bpk -R /tmp/pk upgrade
```
