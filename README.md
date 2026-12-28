# zpq - a libzpaq based compressor (no archiving)

```
zpq 0.9.1 (libzpaq) compressor

Usage: zpq [-cCdfhjklLnNqRStvV] [-j N] [-m METHOD] [file ...]
  -c, --stdout       write to stdout, keep input files
  -C, --no-checksum  disable checksums
  -d, --decompress   decompress
  -f, --force        overwrite output files, allow terminal I/O
  -h, --help         show this help
  -j, --jobs=N       compress with N block workers (default 1)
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
zpq -m "x6,15,192,18,24,22" access.log   # lxf pre-transform + tuned token model
zpq -m "x6,14,9,3,0,2,273,1,0" app.bin     # LZMA-9 + E8E9 (x86 code)
zpq -m "x6,14,5,3,0,2,32,0,0" big.log      # LZMA-5, no filter
```

`xN,14,L,lc,lp,pb,fb,F`: N = log2 block MiB (also LZMA dict size),
L = LZMA level 0..9, lc/lp/pb = 0..8/0..4/0..4, fb = 5..273,
F = 0 none / 1 E8E9 (other filter values are errors; the former value 2,
WBPE, is retired - transform id 13 is reserved and rejected for new
compression, but old WBPE archives still decode via the ZPAQL pcomp
carried in each block header).

`xN,15,M,H,W,C` + CM commands: the lxf pre-transform (id 15) - an LZP-style
token stream (fading hash h = h*M + c, table of 2^H entries, ring window of
2^W bytes, chunk size 2^C) coded by the CM model named in the method string.
M is 2..255 (default 192), H 8..24 (18), W 10..26 (24), C 12..26 (22); 0
selects a field's default. The tuned model for token streams is
`w2,65,26,223,191,0c0,1010,255i1c256ci1,1,1,1,1,2am10,4,1m16ts19t0`.
If the tokens do not shrink the block, the transform is dropped and the raw
bytes are coded by the same model. Example:
`zpq -m "x4,15,192,18,24,22w2,65,26,223,191,0c0,1010,255i1c256ci1,1,1,1,1,2am10,4,1m16ts19t0" log.txt`.

### Auto-selection (levels 1-3)

Bare level digits `-m1`..`-m3` consider lxf per block: the first 64 KiB is
scored with the lxf encoder (tokens per 100 bytes), and a text-classified
block scoring <= 25 switches to an lxf alternative derived from the block's
own ordinary expansion - lxf+LZMA `xN,17,M,H,W,C;<filter-free LZMA base>`
(level 3, LZMA bases), lxf+LZ77 `xN,16,M,H,W,C;<LZ77 base>` (LZ77 bases),
or lxf+CM `xN,15,...`+lxf_chain() (other level-3 bases). The alternative
must also pass whole-block gates: the encoded token ratio stays <= 25%,
and composites need blocks >= 32 KiB and a token stream that itself
scores <= 99 on a small-table rescan. Any rejected alternative restores the
ordinary method; lxf+LZMA falls back to the raw LZMA base and then to store.
On uniform log corpora this auto-selection typically wins 0.3-3% over the
plain method (measured on 42 system logs). A trailing-`l` marker on an
expanded digit method (`36,198,1,0,255l`) requests the same consideration
with a fixed content type.

The block-size argument N is 0..11 for **every** `x...` method: values above
11 are rejected as `invalid block size` (the block reader caps at 2^11 MiB;
before this check larger N silently wrote oversized memory declarations into
the block header — `x12` LZMA archives failed stock zpaq with "M too big").
For LZMA methods (`x...,14,...`) N is further limited to 0..10: the generated
decoder declares pm=N+21, and stock zpaq v7.15 mis-decodes the pm=32 form
(N=11) — zpq's own extraction still round-trips, but the archive is not
portable.

Out-of-range LZMA parameters are parse errors (`invalid LZMA level/lc/lp/pb/fb`),
not silent clamps. Exception: `fb 0..4` is accepted and clamps fast bytes to 5
inside the SDK — it is not necessarily identical to `fb5` because the match
finder's cut value derives from the original `fb` (measured on binary.bin:
fb0/1 produced 61,364 bytes versus 61,354 for fb4/5). Method fields that
would overflow int (block sizes, component parameters, digit-method fields)
are rejected as `method argument too large` instead of wrapping, and unknown
method type characters are rejected as `unsupported method type`.

## Block-level compression workers

`-jN` / `--jobs=N` compresses independent blocks with N workers (N >= 1,
default 1). Read modes (`-d`, `-t`, `-l`) reject N > 1. At most N blocks are
in flight; when all slots are occupied, input stops until the oldest block is
written. Blocks are never repartitioned, transforms within a block remain
sequential, and write-back is ordered, so `-j1` and `-jN` produce
byte-identical archives.

N is a slot bound, not a memory-byte budget. Input/output buffers and
model/transform memory scale with N, block size, and method; choose N for the
available RAM.

## Building

```
make              # optimized for the build machine (-march=native)
make NOAVX2=1     # baseline build for CPUs without AVX2
make test         # round-trip self-test
```

The normal build requires a CPU with AVX2 (2011+).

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
* **libsais** (`lib/libsais.*`, replaces libdivsufsort in libzpaq): Apache-2.0 with LLVM exceptions, (C) 2021-2026 Ilya Grebnov - https://github.com/IlyaGrebnov/libsais

## License

zpq's own code (`zpq.cpp`, `Makefile`, `README.md`) is released into the public domain under [The Unlicense](LICENSE). The bundled third-party components keep their own licenses; see [LICENSE](LICENSE) for the details.
