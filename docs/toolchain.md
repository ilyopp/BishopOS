# Toolchain

Bishop compiles C programs natively with `tcc`, a TinyCC 0.9.28 built against the Bishop libc,
and builds them with `make`, a from-scratch implementation in `system/cmd/make.c`.

## Layout on the disk

| Path | Content |
|------|---------|
| `/usr/bin/tcc` | compiler, assembler, linker and `ar` (`tcc -ar`) |
| `/usr/bin/cc` | link to `tcc` |
| `/bin/make` | make |
| `/bin/sh` | link to `bsh`, used by make recipes and `#!/bin/sh` scripts |
| `/usr/lib/bishop/include` | headers of Bishop's libc |
| `/usr/lib/bishop` | `crt1.o`, `crti.o`, `crtn.o`, `libc.a` |
| `/usr/lib/tcc` | compiler headers (`stdarg.h`, `stddef.h`…), `libtcc1.a`, `runmain.o` |
| `/usr/src/bishop` | sources of libc, bsh, the commands, init and tcc, the tests and `native.mk` |

Programs are linked statically. `tcc -run file.c` compiles and runs in memory, and a file starting
with `#!/usr/bin/tcc -run` can be executed directly.

## Host side

| Target | Result |
|--------|--------|
| `make sysroot` | `build/sysroot` (the tree above) and `build/tcc-cross`, a tcc that runs on the host and builds for Bishop |
| `make test-tcc` | builds libc, bsh, the commands and init with `build/tcc-cross`, then runs the test suite on them, with the libc tests compiled by tcc |
| `make disk-update` | copies `/bin`, `/sbin` and `/usr` into `out/disk.img` |

The system image is still built with gcc: tcc does not optimise and cannot drop unused sections, so
its binaries are about 3.4 times larger and bsh runs about 28 % slower.

## Building Bishop inside Bishop

```
cd /usr/src/bishop
make -f native.mk         # libc.a, libtcc1.a, bsh, every command, init and tcc into out/
make -f native.mk test    # runs the test suite on the binaries in out/bin
```

`out/tcc` rebuilds itself to the same bytes: compiling `system/tcc/tcc.c` with `out/tcc` gives `tcc2`,
compiling it again with `tcc2` gives `tcc3`, and `out/tcc`, `tcc2` and `tcc3` are identical. The same
holds on the host with `native.mk` and `CC=build/tcc-cross`.

## Changes to TinyCC

- `system/tcc/config.h`: x86_64, static linking by default, no bounds checking, no backtraces, paths under `/usr/lib/tcc`.
- `CONFIG_RUNMEM_LOW`: `tcc -run` maps code below 2 GiB, so the non-PIC `libc.a` links in memory.
- `lib/runmain.c`: calls `__libc_init` and flushes stdio of the program run in memory.
- `x86_64-gen.c`: converting a `float` or `double` to `long double` now saves the x87 register that
  holds a pending value, so two converted `long double` arguments no longer overwrite each other.

## make

Supported:

- variables `=`, `:=`, `::=`, `?=`, `+=`, `!=`, `override`, `export`/`unexport`, `define`/`endef`, `undefine`,
  command line and environment variables, target-specific variables;
- functions `subst patsubst strip findstring filter filter-out sort word words wordlist firstword lastword dir
  notdir suffix basename addsuffix addprefix join wildcard realpath abspath if or and foreach call value eval
  shell info warning error origin flavor`, substitution references `$(X:.c=.o)`;
- explicit, pattern (`%`), static pattern and built-in rules (`.c`/`.S`/`.s` to `.o`, `.c`/`.o` to a program),
  order-only prerequisites (`|`), `.PHONY`, `.SILENT`, `.IGNORE`, `.EXPORT_ALL_VARIABLES`, `.DEFAULT_GOAL`;
- `ifeq`, `ifneq`, `ifdef`, `ifndef`, `else if…`, `include`, `-include`;
- recipe prefixes `@ - +`, `$(MAKE)` recursion with `MAKEFLAGS` and `MAKELEVEL`;
- options `-f -C -n -s -k -S -i -B -q -e -r -R -w -j` (recipes always run one at a time).

Not supported: chains of implicit rules through intermediate files (and their removal), double-colon
rules (`::` acts like `:`), pattern-specific variables (`%.o: X = y`), `vpath`, archive members `lib(obj)`,
`.ONESHELL`, `.DELETE_ON_ERROR`, `.SECONDEXPANSION`, `.RECIPEPREFIX`, `-p`, `-W`, parallel jobs.
