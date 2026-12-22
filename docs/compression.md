# Compression and archives

Bishop reads the archive formats other systems ship software in, with tools written for it.

| Command | Reads | Writes | Also installed as |
|---------|-------|--------|-------------------|
| `gzip` | `.gz`, `.tgz` (several members, every header field; `--members` prints where each member ends) | `.gz`, levels 1-9 | `gunzip`, `zcat` |
| `xz -d` | `.xz`, `.txz` (LZMA2, x86 and delta filters, CRC32/CRC64/SHA-256 checks, several blocks and streams) | — | `unxz`, `xzcat` |
| `zstd -d` | `.zst`, `.tzst` (every block type, skippable frames, XXH64 checksum, windows up to 2 GiB) | — | `unzstd`, `zstdcat` |
| `bzip2 -d` | `.bz2`, `.tbz2` (several streams, CRC checks) | — | `bunzip2`, `bzcat` |
| `tar` | plain or compressed archives | plain or `-z` | |
| `ar` | `.deb`, `.a` (GNU and BSD long names) | — | |

## tar

`tar` runs the decompressor as a separate process, so both work at the same time.

- `-z`, `-J`, `-j`, `--gzip`, `--xz`, `--zstd`, `--bzip2` choose the program.
- Without them, `tar -x` and `tar -t` recognise the format from the first bytes, also when the archive comes
  from a pipe.
- `-a` chooses from the archive name when creating (`.tgz`, `.tar.gz`, ...).

Only gzip can compress for now: `tar -cJ` and `tar --zstd -c` stop before touching the output file. A failing filter is reported as
`Child returned status N`, after the filter's own message.

## Safety

The decoders check every size, distance and table against the data actually available and stop with an
error on the first inconsistency; their checksums are always verified. Each one was fed thousands of randomly
damaged files without crashing or hanging. `ar x` refuses member names containing `/` or `..` and drops
set-id bits. `zstd` refuses windows over 128 MiB unless `--long` is given, like the reference tool; `xz`
allocates the dictionary the file declares. xz filter chains are limited to one x86 or delta filter before
LZMA2; other BCJ filters (ARM, PowerPC, ...) are refused.

## Speed

gzip compresses to the same size as GNU gzip at every level and runs within about 30% of its time. The
decoders are slower than the reference libraries (xz about 2x, zstd about 1.4x) but far faster than the
network or disk they read from. gzip, xz, zstd and sha256sum are built with `-O2`, the rest of the system
with `-Os`.

## cpio

`cpio -o` packs the names read from standard input, `cpio -i` unpacks and `cpio -t` lists. Formats are `newc`
(the default, the one the kernel wants for an initramfs) and `odc`. Extraction refuses names with `..` and never
goes through a symbolic link. `-R 0:0` stores every file as root:

```sh
find . | cpio -o -R 0:0 | gzip > ../initramfs.gz
```
