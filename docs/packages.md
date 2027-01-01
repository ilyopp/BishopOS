# Packages

Bishop installs, upgrades and removes software with `bpk`. A package is a tar archive (`.bpk`) built from a
recipe; installed packages are recorded in `/var/lib/bpk`.

## In five minutes

    bpk install htop        install; asks before changing anything
    bpk delete htop         uninstall (bpk remove is the same)
    bpk upgrade             refresh the package lists, then upgrade everything
    bpk search editor       find software
    bpk info htop           details
    bpk list                what is installed

A name comes from Bishop's own packages when they have it, otherwise from the first of Debian, Arch
(with the AUR) and Alpine that has it. `bpk install arch/htop`, `debian/htop` or `alpine/htop` picks the
source. A misspelled name gets suggestions. `-y` answers yes to every question, for scripts.

`show`, `purge`, `uninstall` and `full-upgrade` are other names for `info`, `delete` and `upgrade`.

## Commands

| Command | Effect |
|---------|--------|
| `bpk build [-s] [-z] [-o dir] recipe-dir` | runs the recipe and writes `name-version-release.bpk` (`-z`: compressed; `-s`: only downloads and checks the sources) |
| `bpk index dir` | writes `dir/INDEX`, the list of packages a repository offers |
| `bpk install name...` | installs packages from the repositories, dependencies first |
| `bpk install file.bpk...` | installs package files directly |
| `bpk upgrade` | moves every installed package to the newest version in the repositories |
| `bpk remove name...` | removes packages, refusing if another package depends on them |
| `bpk list` | installed packages |
| `bpk update [source...]` | downloads and checks the package lists of foreign sources |
| `bpk search [word...]` | packages offered by the repositories and the foreign sources |
| `bpk info name...` | version, description, dependencies, size |
| `bpk info source/name...` | a package of a foreign source, as its index describes it |
| `bpk install source/name...` | installs foreign packages and their dependencies from that source |
| `bpk remove source/name...` | removes foreign packages, refusing if another one of the source still needs them |
| `bpk files source/name...` | files of an installed foreign package |
| `bpk autoremove` | removes packages, Bishop's and foreign, installed only as dependencies that nothing needs any more |
| `bpk run source [command...]` | runs a command (default `sh`) in the view of a source |
| `bpk files name...` | files installed by a package |
| `bpk owner path...` | package that installed a file |
| `bpk check [name...]` | compares installed files with their recorded SHA-256, type, mode and link target |

Options, before the command: `-r root` works on another root directory (used to assemble the disk image),
`-R dir` adds a repository, `-f` overrides conflict and dependency checks or reinstalls the same version,
`-n` installs foreign packages without their dependencies, `-s` skips maintainer scripts and the base
system of a source, `-y` builds AUR packages without asking, `-k` keeps their build tools, `-v` reports successful checks.

## Foreign sources

bpk also reads the repositories of Debian (and Ubuntu), Arch and Alpine. Each source is a line of
`/etc/bpk.conf` or `/etc/bpk/sources`; several lines with the same name form one source. The
`bpk-keys` package installs the keys below and these defaults in `/etc/bpk/sources` (edit or empty
it to choose your own; `stable` and `latest-stable` follow each new release):

    source debian deb https://deb.debian.org/debian,https://ftp.debian.org/debian stable main
    source debian deb https://security.debian.org/debian-security stable-security main
    source arch arch https://geo.mirror.pkgbuild.com,https://mirror.rackspace.com/archlinux core extra
    source aur aur https://aur.archlinux.org into arch
    source alpine apk https://dl-cdn.alpinelinux.org/alpine/latest-stable,https://mirrors.edge.kernel.org/alpine/latest-stable main community

URLs separated by commas are mirrors of the same repository: when a download fails, bpk tries the
next one; what it gets is still checked against the same keys. A line bpk cannot read is reported
and ignored, so a typo never blocks Bishop's own packages. Every download is capped: a package at
the size its signed index gives, anything else at 1 GiB (`wget --max-size`). Debian and Alpine
indexes must never be older than the copy already accepted (the Date field, or the time of
`APKINDEX` inside the signed archive). In `/etc/bpk/keys/alpine/revoked`, a key file name or the
SHA-256 of a key file stops that key from signing anything.

The words after the URL are the suite and components (deb) or the repository names (arch, apk).
URLs may be `https://`, `http://` or `file:///` (a local mirror or a USB stick).

Trust comes from keys in `/etc/bpk/keys/SOURCE/`, never from the network:

| Type | Keys | What is signed |
|------|------|----------------|
| deb | OpenPGP `*.asc`, `*.gpg` | `InRelease`, which lists the SHA-256 of `Packages.xz`; a `Valid-Until` in the past is refused |
| arch | OpenPGP `*.asc`, `*.gpg`, plus `revoked` (one fingerprint per line) | each package; the database itself is unsigned, so only https or file mirrors are allowed |
| apk | RSA public keys `NAME.rsa.pub` | `APKINDEX.tar.gz` (RSA with SHA-1 or SHA-256, as Alpine signs) |

A Debian `InRelease` must also be signed for the suite asked for (its `Suite` or `Codename`), and its
`Date` may never go back from the last one accepted (`/var/lib/bpk/sources/NAME/dates`), so a mirror
cannot replay an old, signed but vulnerable state. Names and versions with unexpected characters are
dropped and control characters in descriptions become spaces.

`bpk vercmp deb|arch|apk A B` compares two versions as dpkg, pacman or apk would (pacman's rules
were checked against its own `vercmp` on thousands of random pairs).

`bpk update` turns each source into one tab-separated index in `/var/lib/bpk/sources/NAME/index`,
written atomically: when a download or a check fails, the previous index stays. Dependencies are
kept in one notation for all formats (`name>=1.2`, alternatives joined by `|`), and each package keeps
the checksum its format provides for the later download. The three public sources above give about
115,000 packages and update in about ten seconds.

### Running foreign programs

After an install, every command of a source (`usr/bin`, `bin`, `usr/sbin`, `sbin`, `usr/local/bin`)
gets a link in `/var/lib/bpk/bin`, at the end of the default `PATH`: Bishop's own commands win, then
the sources in configuration order or as `pin` decides. Typing `htop` runs the right one.

Each program runs in the view of its source: a private mount namespace (a user namespace too when
not root) where `/usr`, `/var`, `/opt` and the rest are the source's tree, so its own C library and
data files are used and Bishop's are never touched. `/dev`, `/proc`, `/sys`, `/tmp`, `/home`,
`/root`, `/mnt` and `/media` are Bishop's, `/etc` is the source's own and persistent, with Bishop's
`resolv.conf`, `hosts`, `hostname` and `localtime` mounted read-only on top. Bishop's accounts are
added to the source's own `passwd` and `group` (by name, skipping ids already taken), so packages
can still create their system users;
`/run` is the real one (Wayland, D-Bus and device sockets work across), `/boot` and `/srv` are the real ones, `/etc/os-release` is Bishop's, and all of Bishop is reachable under `/run/host`. The view shares files with the
system on purpose; it is not a sandbox.

Programs downloaded outside bpk run directly too: once a deb source has `libc6`, bpk links
`/lib64/ld-linux-x86-64.so.2` and `/usr/lib/x86_64-linux-gnu` to it, and once an apk source has
`musl`, `/lib/ld-musl-x86_64.so.1` and `/etc/ld-musl-x86_64.path`. `pin glibc NAME` and
`pin musl NAME` choose another source. bpk only replaces links it made.

Maintainer scripts run in the view of their source: `preinst`/`postinst`/`prerm`/`postrm` for deb,
the functions of `.INSTALL` for Arch, `.pre-install` and the rest for Alpine. They start in `/`, in the `C.UTF-8`
language, with the source's own `/etc/shadow`; Arch scripts find `vercmp`. A failing pre-install
script stops the install; other failures, or a script whose interpreter is not installed in the
source, are reported. Post-install scripts run once the whole batch is unpacked, as dpkg does; if
a batch stops half way, the scripts still owed are listed in `var/lib/bpk/pending` and run by the
next operation on that source. Arch's transaction hooks (`usr/share/libalpm/hooks/*.hook`, overridden
or disabled by `etc/pacman.d/hooks/`) run around installs and removals, as pacman runs them; a
`PreTransaction` hook with `AbortOnFail` that fails stops the operation before anything changes.
Before an install, path triggers see the files of the version already installed.
The first install into a source brings its base system first, so these scripts find a shell: the
packages Debian marks Essential, the provider of `sh` with `filesystem`, `coreutils`, `findutils`,
`grep` and `sed` for Arch, or the provider of `/bin/sh` for Alpine.
`-s` skips scripts and the base system.

### Third-party repositories

A repository that builds on a distribution (Spotify, Google, a PPA, an Arch user repository) joins
that source with `into`, keeping its own keys in `/etc/bpk/keys/NAME/`:

    source spotify deb https://repository.spotify.com stable non-free into debian

Its packages are installed as `debian/...` in Debian's tree, with dependencies taken from Debian;
its key only ever verifies its own index, never Debian's.

### The AUR

    source aur aur https://aur.archlinux.org into arch

adds the Arch User Repository to the arch source (it is in the default sources). `bpk update` reads
its package list as a stream; a name that an official Arch repository already has keeps the official
package, and an AUR package cannot provide a name the official repositories provide. `bpk search`
marks AUR packages with `[AUR]`, and they install like any other: `bpk install arch/NAME`.

Nobody checks what is published on the AUR, so bpk shows each recipe (`PKGBUILD` and its `.install`
file) before anything is built, and builds only after `y` on a terminal or with `-y`. The build runs
`makepkg` in the view of the arch source as the unprivileged user `bpkbuild`, in its own session,
without a way to regain privileges, with `base-devel` and the package's build dependencies installed
from Arch first. Every process of that user is stopped before bpk reads the result, which is then
installed like an Arch package. The AUR list and recipes are only fetched over https.
What the install pulled in only to build (`base-devel`, build dependencies) is removed again
afterwards; `-k` keeps it for the next build.

### Choosing a source

A name without a source, as in `bpk install htop`, comes from Bishop's own repositories when they
have it (or when it is already installed from them), otherwise from the first source of the
configuration that has it. `bpk remove htop` finds the source it was installed from. Two more lines
of `/etc/bpk.conf` or `/etc/bpk/sources` change this:

    pin htop arch            # htop always comes from the arch source
    pin make bishop          # make always comes from Bishop's repositories
    hold debian/libc6 bsh    # never changed, not even for another package (unless -f)

The last `pin` of a name wins. Packages installed only to satisfy dependencies are marked in
`var/lib/bpk/auto` (of the source tree, or of the system for Bishop's own packages); installing one
by name unmarks it, and `bpk autoremove` removes the marked ones that no remaining package needs.

### Installing

Each source installs into its own tree, `/var/lib/bpk/roots/NAME/`, with its own package database
inside it: Debian's glibc, Arch's glibc and Alpine's musl never share a file, so the sources cannot
conflict with each other or with Bishop. Inside one source, bpk resolves dependencies with that
format's own rules: versioned relations, virtual packages (`Provides`), alternatives (`a | b`, the
first that can be satisfied wins), conflicts and Debian's `Breaks`, and cycles. A failed alternative
is undone before the next one is tried.

Before anything is unpacked, each package is checked against its signed index:

| Type | Check |
|------|-------|
| deb | size and SHA-256 from the signed `Packages` |
| arch | size and SHA-256 from the database, and the OpenPGP signature of the package itself (`%PGPSIG%`) |
| apk | SHA-1 of the control part from the signed index, then the SHA-256 of the data part from the control part |

The package is then unpacked and installed with the same journal and conflict checks as a Bishop
package (`bpk check -r /var/lib/bpk/roots/NAME` verifies it later). Maintainer scripts are kept in
`/var/lib/bpk/scripts/NAME` inside the tree, not run. Downloads stay in `/var/cache/bpk/NAME`.
`bpk upgrade` also upgrades the foreign packages that have a newer version.

`tests/data/deb-version-pairs` holds 2000 random Debian version pairs; bpk orders all of them as
Debian's own `dpkg --compare-versions` does, checked inside Bishop with the dpkg of the debian source.

Arch signing subkeys count only with their embedded back-signature; SHA-1 self-signatures are accepted
only when made before 2019, as GnuPG does, which every current Arch packager key passes.

`tools/gen-source-fixtures.py` builds small signed repositories for `tests/cmd/bpksources.bsh`.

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

- Sources are files next to the recipe, absolute paths or addresses (`https://…`, or `NAME::https://…` to choose
  the file name). Each is checked against `sha256sums`; `SKIP` skips the check, but never for a download.
  Archives (`.tar`, `.tar.gz`, `.tar.xz`, `.tar.zst`…) are extracted into `$SRC`, other files are copied there.
  Downloads are kept in `/var/cache/bpk/sources` (`~/.cache/bpk/sources` for a user, or `$BPK_SOURCES`).
- `finish`, if the recipe defines it, runs in `$PKG` after `package`.
- `split=dev` moves headers, static libraries, `.so` links, `pkg-config`, CMake and similar files into a second
  package, `NAME-dev`, which needs `NAME` and the packages of `devdepends`. Any other word PART of `split` makes
  a package `NAME-PART` from what the recipe puts in `$PKG.PART`; it needs the packages of `depends_PART`.
- `build` and `package` run in `$SRC`. Everything placed under `$PKG` becomes the package.
- `backup` lists configuration files. If the installed copy was changed, an upgrade keeps it and writes the
  new one next to it as `.bpknew`; a removal keeps it as `.bpksave`.
- `name` uses `a-z 0-9 + _ . -`, `version` uses letters, digits and `+ _ . ~`, `release` is a number.
- `SOURCE_DATE_EPOCH`, when set, fixes the time stored in the archive so two builds give the same bytes.

Versions compare segment by segment, numbers numerically: `1.9 < 1.10`, `1.0~rc1 < 1.0 < 1.0a`.

## Package format

A tar archive, compressed with gzip or not, files owned by root, holding:

- `.PKGINFO`: `key = value` lines (name, version, release, desc, depends, makedepends, backup, size);
- `.MANIFEST`: one line per entry, tab separated: type (`f`, `d`, `l`), octal mode, SHA-256 or link target,
  path;
- the files, relative to `/`.

A repository is a directory of packages and its `INDEX` (name, version, release, SHA-256 of the archive,
file, dependencies, description, tab separated). Repositories are listed in `/etc/bpk.conf` as
`repo /path` lines.

## Bishop's online repository

`/etc/bpk.conf` also lists `repo URL` lines: `https://`, `http://` or `file://`. `bpk update` downloads
`INDEX` and `INDEX.sig` from each, and keeps the list only if it is signed by a key of
`/etc/bpk/keys/bishop/*.pub` and is not older than the list already accepted, so a mirror cannot bring back
an old version. `bpk upgrade` then downloads the newer packages and checks each against the SHA-256 of the
signed list. The security comes from the signature, not from https. Bishop's own repository is the latest
release of the project on GitHub (`packages/base/REPO`).

    bpk update && bpk upgrade

More addresses after the first one are mirrors, tried in order when a download fails or does not match the
signed list:

    repo https://first.example/bishop https://second.example/bishop

A system installed before this line was added keeps its `/etc/bpk.conf`; add it by hand:

    echo repo https://github.com/ilyopp/bishop-packages/releases/latest/download >> /etc/bpk.conf

To publish, with the GitHub command line `gh` logged in:

1. raise `packages/base/VERSION` (an upgrade only takes a newer version);
2. commit, push, and wait for the `image` and `ports` builds on GitHub;
3. `make dist`, then `make release`: the first downloads what GitHub built from this commit, checks where each file comes from,
   and signs the list with `~/.config/bishop/repo.key` (`KEY=` to change it), a key that never leaves the computer. The second
   creates the GitHub release `vVERSION` with every package (but those named in `UNPUBLISHED`),
   `INDEX` and `INDEX.sig`.

The key is made once with `bpk keygen ~/.config/bishop/repo.key`, which prints the public key to put in
`packages/base/bpk-keys/keys/bishop/`. Keep a copy of the secret key away from the computer: without it, no
installed system accepts a new list until its key file is changed by hand. `bpk sign KEY DIR` signs any
repository made with `bpk index DIR`; `bpk sign KEY FILE` signs a file into `FILE.sig`, which
`bpk verify FILE` checks against the trusted keys.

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
| `bpk-keys` | keys of the Debian, Arch and Alpine archives, default foreign sources |
| `libc` | `/usr/lib/bishop`: headers, `libc.a`, start files |
| `bsh` | `/bin/bsh`, `/bin/sh` |
| `utils` | every command in `system/cmd/` except make, bpk and bedit |
| `make`, `bpk`, `bedit`, `init` | one program each |
| `tcc` | `/usr/bin/tcc`, `/usr/bin/cc`, `/usr/lib/tcc` |
| `bishop-src` | `/usr/src/bishop`: sources, tests and recipes |

The version of all of them is `packages/base/VERSION`. On the host, `make packages` builds them from the gcc
build into `out/packages`, and the disk image is assembled with `bpk -r` from those packages, with a copy
of the repository in `/var/cache/bpk`. `make disk-update` refreshes programs in an existing image without
touching its package database, so `bpk check` reports them as modified until `make disk-reset`. Inside Bishop:

```
cd /usr/src/bishop/packages/base
sh build-all.sh /tmp/pk        # builds everything with tcc, then the packages and their index
bpk -R /tmp/pk upgrade
```
