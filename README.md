# zpq - a libzpaq based compressor (no archiving)

```
zpq 0.9.1 (libzpaq) compressor

Usage: zpq [-cdfhkLlNnqVv] [-m METHOD] [file ...]
  -c, --stdout       write to stdout, keep input files
  -d, --decompress   decompress
  -f, --force        overwrite output files, allow terminal I/O
  -h, --help         show this help
  -k, --keep         keep input files
  -l, --list         list archive contents
  -L, --license      display software license
  -n, --no-name      do not store the original file name in the archive
  -N, --name         store the original file name in the archive (default)
  -m, --zpaq METHOD  zpaq method: level 0..5 or libzpaq "x..." string
                     (default -m4)
  -H, --hash ALGO     segment checksum: none, sha1 (default), sha256,
                     crc32, crc32c, crc64, xxh64
  -q, --quiet        suppress warnings
  -t, --test         test archive integrity (SHA-1)
  -v, --verbose      verbose mode
  -V, --version      display version number
```

`zpq` is a file compression tool built around the **zpaq** architecture, featuring a traditional gzip/xz/zstd-style command-line interface.

It prioritizes maximum compression density over speed.

Additional features:
 * libsais replaces libdivsufsort
 * liblzma is included from zpaqf

```
zpq -m 0 big.bin                           # store only
zpq -m 14,128,0 big.log                    # libzpaq default: LZ77, 16 MiB blocks
zpq -m "x6.3ci1m" book.txt                 # BWT + order-0 CM + order-1 ISSE + MIX
zpq -m "x4.3ci1" small.txt                 # BWT + CM + ISSE, 16 MiB blocks
zpq -m "x6,14,9,3,0,2,273,2,1" access.log  # LZMA-9 + WBPE + capital, 64 MiB blocks
zpq -m "x6,14,9,3,0,2,273,1,0" app.bin     # LZMA-9 + E8E9 (x86 code)
zpq -m "x6,14,5,3,0,2,32,0,0" big.log      # LZMA-5, no filter
```

`xN,14,L,lc,lp,pb,fb,F,G`: N = log2 block MiB (also LZMA dict size),
L = LZMA level 0..9, lc/lp/pb = 0..8/0..4/0..4, fb = 5..273,
F = 0 none / 1 E8E9 / 2 WBPE, G = WBPE capital transform 0/1.

## Building

```
make              # ./zpq, optimized for the build machine (-march=native)
make NOAVX2=1     # ./zpq-noavx2: no AVX2 anywhere (see below)
make test         # round-trip self-test
```

The normal build requires a CPU with AVX2 (2011+): the ZPAQL JIT emits AVX2
code for MIX operations and zpq refuses to start without AVX2 support.

`make NOAVX2=1` builds `./zpq-noavx2` for older CPUs: the JIT falls back to
SSE/scalar code paths, the AVX2 startup check is compiled out, and the
binary is compiled for `-march=x86-64-v2` (SSE4.2, 2008+ CPUs; override with
`NOAVX2_MARCH=...`, minimum SSE4.1 e.g. `-march=penryn` for the vector MIX
paths). Compression output is byte-identical to the normal build, and
archives are fully interchangeable between the two.

## Benchmark

~14 MB log (100k lines from [supercomputer log](https://www.usenix.org/cfdr-data#hpc4)), single thread, x86-64 Linux build. Other tools shown for comparison
zpq rows at the bottom. Numbers are machine-dependent.

| Configuration                                 | c/d |  Wall(s) |  User(s) |   Sys(s) |   Memory(MB) |  Size(bytes) |   Ratio(%) |
|-----------------------------------------------|-----|----------|----------|----------|--------------|--------------|------------|
| lz4                                           | c   |     0.03 |     0.02 |     0.02 |         18.2 |      1394671 |       9.72 |
| lz4                                           | d   |     0.02 |     0.02 |     0.00 |         18.1 |            - |          - |
| gzip                                          | c   |     0.11 |     0.11 |     0.00 |          7.4 |       836843 |       5.83 |
| gzip                                          | d   |     0.01 |     0.01 |     0.00 |          7.4 |            - |          - |
| zstd                                          | c   |     0.03 |     0.03 |     0.01 |         21.0 |       816004 |       5.69 |
| zstd                                          | d   |     0.01 |     0.01 |     0.00 |          7.4 |            - |          - |
| zstd -11                                      | c   |     0.29 |     0.28 |     0.02 |         40.7 |       668096 |       4.66 |
| zstd -11                                      | d   |     0.01 |     0.01 |     0.00 |          7.8 |            - |          - |
| xz                                            | c   |     2.97 |     2.95 |     0.03 |        114.8 |       533844 |       3.72 |
| xz                                            | d   |     0.04 |     0.04 |     0.00 |         28.3 |            - |          - |
| zpq -m"x6,14,9,3,0,2,273,2,1"                 | c   |     5.17 |     5.13 |     0.03 |         85.7 |       408964 |       2.85 |
| zpq -m"x6,14,9,3,0,2,273,2,1"                 | d   |     0.14 |     0.14 |     0.00 |         16.3 |            - |          - |
| kanzi -c -l 9                                 | c   |     3.58 |     3.49 |     0.05 |        857.6 |       253513 |       1.77 |
| kanzi -c -l 9                                 | d   |     3.40 |     3.36 |     0.02 |        844.3 |            - |          - |
| kanzi -c -t lzpx -e tpaqx                     | c   |     0.37 |     0.73 |     0.11 |       1046.4 |       289546 |       2.02 |
| kanzi -c -t lzpx -e tpaqx                     | d   |     0.38 |     0.75 |     0.12 |       1041.4 |            - |          - |
| zpq                                           | c   |    10.56 |    10.52 |     0.03 |        104.8 |       275553 |       1.92 |
| zpq                                           | d   |    10.58 |    10.56 |     0.01 |         90.5 |            - |          - |
| zpq -m511                                     | c   |    31.39 |    31.30 |     0.03 |        288.5 |       237553 |       1.66 |
| zpq -m511                                     | d   |    31.27 |    31.20 |     0.02 |        274.8 |            - |          - |

Build and test:

```
make
make test
```

## Segment checksums (-H)

Each segment ends with a checksum of the uncompressed data, verified by
`zpq -t` and on decompression. `-H` selects the algorithm:

| `-H` | Digest | On-disk marker | Stock zpaq/zpaqf compatible? |
|---|---|---|---|
| `sha1` (default) | 20 B | `253` + digest | yes (standard ZPAQ) |
| `none` | — | `254` | yes (standard ZPAQ) |
| `crc32` | 4 B | `251` + digest | no (zpq extension) |
| `crc32c` | 4 B | `250` + digest | no (zpq extension) |
| `crc64` | 8 B | `249` + digest | no (zpq extension) |
| `xxh64` | 8 B | `248` + digest | no (zpq extension) |
| `sha256` | 32 B | `247` + digest | no (zpq extension) |

- The default `sha1` (and `none`) produce **byte-identical archives to
  previous zpq versions and to stock zpaq** — verified against zpaq 7.15:
  stock zpaq extracts them correctly, and `zpq -t` verifies stock archives.
- The other algorithms each use their own unique extension marker
  (`247`–`251`, numbering down, assigned in `hashalgos.h`) followed by the
  big-endian digest. Stock tools reject such archives cleanly
  ("missing end of segment marker"); `zpq` reads them
  transparently — decompression needs no flag, and `-t` auto-detects the
  algorithm (retrying once; pass `-H <algo>` with `-t` to skip the retry).
  `-t` still fails on archives with no checksum.
- `crc64` is CRC-64/XZ (the variant xz uses); `xxh64` is xxHash64 with
  seed 0 (the variant zstd uses); `crc32c` is the Castagnoli CRC (SSE4.2
  instruction set). All digests are stored big-endian.
- SHA-1 and SHA-256 are hardware-accelerated (SHA-NI) when the CPU
  supports it, with a software fallback that produces identical digests
  (see Credits). Measured on a Ryzen AI 9 HX 375: SHA-1 465 → 1043 MB/s,
  which speeds up `-m0` store mode ~20% while keeping full checksums.
- `crc32c` uses the SSE4.2 hardware `crc32` instruction when available
  (runtime cpuid dispatch, slice-by-8 table fallback); `crc32`/`crc64`
  use slice-by-8 tables. Checksum speeds on the same machine: xxh64
  9.2 GB/s, crc32c 5.4 GB/s, crc32 1.4 GB/s, crc64 1.3 GB/s, sha1 1.0
  GB/s, sha256 1.0 GB/s — so in `-m0` store mode `-H crc32c`/`xxh64`
  are now faster end-to-end than the default sha1 (1.06s/0.98s vs 1.20s
  per 256 MiB).

## Content sniffing

When compressing with a level shorthand (`-m1`..`-m5`), zpq performs quick
**heuristic content sniffing** on the first 64 KiB of input to pick the model
type, instead of zpaq v7.15's full per-fragment analysis:

* **t=2 (x86):** E8/E9 call/jmp opcodes with plausible rel32 targets
  (≥8 hits, ≥0.2% density) → enables the E8E9 transform
* **t=1 (text):** ≤5% control bytes → enables the text model
* **t=0 (binary):** otherwise

## Credits & Acknowledgments
* **zpaq / libzpaq:** (C) Matt Mahoney, public domain - https://www.mattmahoney.net/dc/zpaq.html
* **zpaqf:** fork of zpaq v7.15 by Kaido Orav - https://github.com/kaitz/zpaqf (source of `lib/libzpaq.*`)
* **LZMA SDK (`lib/liblzma/`):** public domain, (C) 2026 Igor Pavlov (7-Zip project)
* **WBPE** (in libzpaq): (C) 2011 Dell Inc., written by Matt Mahoney, GPL v3
* **libsais** (`lib/libsais.*`, replaces libdivsufsort in libzpaq): Apache-2.0 with LLVM exceptions, (C) 2021-2026 Ilya Grebnov - https://github.com/IlyaGrebnov/libsais
* **SHA-NI acceleration** (`lib/sha1-x86.c`, `lib/sha256-x86.c`, glue in `shani.cpp`): public domain, (C) Jeffrey Walton - https://github.com/noloader/SHA-Intrinsics — runtime-dispatched via cpuid, software fallback for older CPUs, digests identical

## License

zpq's own code (`zpq.cpp`, `Makefile`, `README.md`) is released into the public domain under [The Unlicense](LICENSE). The bundled third-party components keep their own licenses; see [LICENSE](LICENSE) for the details.
