# zpq - a libzpaq based compressor (no archiving)

```
zpq 0.9.1 (libzpaq) compressor

Usage: zpq [-cCdfhklLnNqRStvV] [-T N] [-m METHOD] [file ...]
  -c, --stdout       write to stdout, keep input files
  -C, --no-checksum  disable checksums
  -d, --decompress   decompress
  -f, --force        overwrite output files, allow terminal I/O
  -h, --help         show this help
  -k, --keep         keep input files
  -l, --list         list archive contents
  -L, --license      display software license
  -m, --zpaq METHOD  zpaq method: level 0..5 or libzpaq "x..." string
                     (default -m4)
  -n, --no-name      do not store or restore name/mode/mtime
  -N, --name         store the original file name in the archive (default)
  -q, --quiet        suppress warnings
  -R, --recover      continue after checksum errors
  -S, --suffix=SUF   set archive suffix (default .zpq)
  -t, --test         test archive integrity (SHA-1)
  -T, --threads=N    compress with N block workers; 0 = all cores
                     (default 1)
  -v, --verbose      verbose mode
  -V, --version      display version number
```

`zpq` is a file compression tool built around the **zpaq** architecture,
with a traditional gzip/xz/zstd-style command-line interface. It prioritizes
maximum compression density over speed. libsais replaces libdivsufsort;
liblzma comes from zpaqf.

```
zpq -m 0 big.bin                        # store only
zpq -m 14,128,0 big.log                 # LZ77, 16 MiB blocks
zpq -m "x4.3ci1" book.txt               # BWT + CM + ISSE
zpq -m 3 access.log                     # auto: lxf pre-transform + token model
zpq -m "x6,14,9,3,0,2,273,1,0" app.bin   # LZMA-9 + E8E9 (x86 code)
```

`-m` takes a level digit 0..5 or a libzpaq `"x..."` config string:

* `xN,14,L,lc,lp,pb,fb,F` — LZMA. N = log2 block MiB (also the dict size),
  L = level 0..9, lc/lp/pb = 0..8/0..4/0..4, fb = 5..273 (0..4 clamp to 5
  inside the SDK), F = 0 none / 1 E8E9. Out-of-range values are errors.
* `xN,15,M,H,W,C` + CM commands — the lxf pre-transform (id 15): an
  LZP-style token stream coded by the CM model named in the string.
  Blocks where the tokens do not shrink the input are coded raw by the
  same model.

For text-classified input, levels 1..3 automatically consider lxf per block
and keep it only when it wins (typically 0.3-3% on system logs, measured on
42 of them); level 4 does the same for blocks >= 4 MiB (below that the
native CM wins; mid-size real logs may lose up to ~0.6% while LZP-friendly
data gains ~3x). Transform id 13 is reserved.

## Threading

`-TN` compresses independent blocks with N workers (0 = all cores, default
1), like xz/zstd. Read modes (`-d`, `-t`, `-l`) reject N > 1. Archives are
byte-identical for any N. N is a slot bound, not a memory budget: memory
scales with N, block size, and method.

## Building

```
make              # optimized for the build machine (-march=native)
make NOAVX2=1     # baseline build for CPUs without AVX2
make test         # round-trip self-test
```

The normal build requires a CPU with AVX2 (2011+).

## Benchmark

~14 MB log (100k lines from [supercomputer log](https://www.usenix.org/cfdr-data#hpc4)), single thread, x86-64 Linux. Numbers are machine-dependent.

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
| kanzi -c -l 9                                 | c   |     3.58 |     3.49 |     0.05 |        857.6 |       253513 |       1.77 |
| kanzi -c -l 9                                 | d   |     3.40 |     3.36 |     0.02 |        844.3 |            - |          - |
| kanzi -c -t lzpx -e tpaqx                     | c   |     0.37 |     0.73 |     0.11 |       1046.4 |       289546 |       2.02 |
| kanzi -c -t lzpx -e tpaqx                     | d   |     0.38 |     0.75 |     0.12 |       1041.4 |            - |          - |
| zpq                                           | c   |    10.56 |    10.52 |     0.03 |        104.8 |       275553 |       1.92 |
| zpq                                           | d   |    10.58 |    10.56 |     0.01 |         90.5 |            - |          - |
| zpq -m511                                     | c   |    31.39 |    31.30 |     0.03 |        288.5 |       237553 |       1.66 |
| zpq -m511                                     | d   |    31.27 |    31.20 |     0.02 |        274.8 |            - |          - |

## Content sniffing

Level shorthands (`-m1`..`-m5`) sniff the first 64 KiB to pick the model
type instead of zpaq v7.15's full per-fragment analysis:

* **t=2 (x86):** E8/E9 call/jmp opcodes with plausible rel32 targets
  → enables the E8E9 transform
* **t=1 (text):** ≤5% control bytes → enables the text model
* **t=0 (binary):** otherwise

## Credits & Acknowledgments
* **zpaq / libzpaq:** (C) Matt Mahoney, public domain - https://www.mattmahoney.net/dc/zpaq.html
* **zpaqf:** fork of zpaq v7.15 by Kaido Orav - https://github.com/kaitz/zpaqf (source of `lib/libzpaq.*`)
* **LZMA SDK (`lib/liblzma/`):** public domain, (C) 2026 Igor Pavlov (7-Zip project)
* **libsais** (`lib/libsais.*`, replaces libdivsufsort in libzpaq): Apache-2.0 with LLVM exceptions, (C) 2021-2026 Ilya Grebnov - https://github.com/IlyaGrebnov/libsais

## License

zpq's own code (`zpq.cpp`, `Makefile`, `README.md`) is released into the public domain under [The Unlicense](LICENSE). The bundled third-party components keep their own licenses; see [LICENSE](LICENSE) for the details.
