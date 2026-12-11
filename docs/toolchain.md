# Toolchain

Bishop compiles C programs natively with `tcc`, a TinyCC 0.9.28 built against the Bishop libc,
and builds them with `make`, a from-scratch implementation in `cmd/make.c`.

## Layout on the disk

| Path | Content |
|------|---------|
| `/usr/bin/tcc` | compiler, assembler, linker and `ar` (`tcc -ar`) |
| `/usr/bin/cc` | link to `tcc` |
| `/bin/make` | make |
| `/bin/sh` | link to `bsh`, used by make recipes and `#!/bin/sh` scripts |
| `/usr/include` | libc headers |
| `/usr/lib` | `crt1.o`, `crti.o`, `crtn.o`, `libc.a` |
| `/usr/lib/tcc` | compiler headers (`stdarg.h`, `stddef.h`…), `libtcc1.a`, `runmain.o` |

Programs are linked statically. `tcc -run file.c` compiles and runs in memory, and a file starting
with `#!/usr/bin/tcc -run` can be executed directly.

## Host side

| Target | Result |
|--------|--------|
| `make sysroot` | `build/sysroot` (the tree above) and `build/tcc-cross`, a tcc that runs on the host and builds for Bishop |
| `make test-tcc` | builds libc, bsh, the commands and init with `build/tcc-cross`, then runs the test suite on them |
| `make disk-update` | copies `/bin`, `/sbin` and `/usr` into `out/disk.img` |

The system image is still built with gcc: tcc does not optimise and cannot drop unused sections, so
its binaries are about 3.4 times larger and bsh runs about 28 % slower.

## Changes to TinyCC

- `tcc/config.h`: x86_64, static linking by default, no bounds checking, no backtraces, paths under `/usr/lib/tcc`.
- `CONFIG_RUNMEM_LOW`: `tcc -run` maps code below 2 GiB, so the non-PIC `libc.a` links in memory.
- `lib/runmain.c`: calls `__libc_init` and flushes stdio of the program run in memory.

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
