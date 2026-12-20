#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <unistd.h>
#include <sys/stat.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "libzpaq.h"
#pragma GCC diagnostic pop

// zpq-local (branch hash): selectable segment checksums (-H switch)
#include "hashalgos.h"

/* The libzpaq JIT emits AVX2 instructions for MIX operations with m>=16
 * (lib/libzpaq.cpp) with no runtime CPU detection of its own, so refuse
 * to run on machines without AVX2 instead of crashing with SIGILL.
 * Detection code ported from zpaqf's zpaq.cpp. */
#if (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)) && !defined(NOJIT) && !defined(NOAVX2)
  #if defined(_MSC_VER) && !defined(__clang__)
    #include <intrin.h>
  #else
    #include <cpuid.h>
  #endif
  #define ZPQ_CHECK_AVX2 1
#endif

#ifdef ZPQ_CHECK_AVX2
/* Return true if the CPU and OS support AVX2 */
static bool detectAVX2() {
#if defined(_MSC_VER) && !defined(__clang__)
  int r[4] = {0};
  __cpuid(r, 0);
  if (r[0] < 7) return false;
  __cpuid(r, 1);
  if (!(unsigned(r[2]) & (1u << 27))) return false;   // OSXSAVE
  if ((_xgetbv(0) & 6) != 6) return false;            // OS saves YMM
  __cpuidex(r, 7, 0);
  return (unsigned(r[1]) & (1u << 5)) != 0;           // AVX2
#else
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (__get_cpuid_max(0, 0) < 7) return false;
  __cpuid_count(1, 0, a, b, c, d);
  if (!(c & (1u << 27))) return false;                // OSXSAVE
  unsigned xa = 0, xd = 0;
  __asm__(".byte 0x0f,0x01,0xd0" : "=a"(xa), "=d"(xd) : "c"(0)); // xgetbv
  if ((xa & 6) != 6) return false;                    // OS saves YMM
  __cpuid_count(7, 0, a, b, c, d);
  return (b & (1u << 5)) != 0;                        // AVX2
#endif
}
#endif

#define ZPQ_LICENSE \
  "zpq is released into the public domain. Third-party code in lib/ keeps\n" \
  "its own license: libsais is Apache-2.0 with LLVM exceptions, and\n" \
  "libzpaq's WBPE filter is GPL-3, so binaries built with it are distributed\n" \
  "under GPL-3. See LICENSE."
#define ZPQ_VERSION      "0.9.1"
#define ZPQ_CREDITS \
  "The libzpaq code (lib/libzpaq.*) is by Matt Mahoney, released into\n" \
  "the public domain (WBPE part: GPL-3, (C) 2011 Dell Inc.). The suffix\n" \
  "array construction is libsais (lib/libsais.*), Apache-2.0 with LLVM\n" \
  "exceptions, (C) 2021-2026 Ilya Grebnov. liblzma (lib/liblzma/) is public\n" \
  "domain, (C) Igor Pavlov (7-Zip). SHA-1/SHA-256 are accelerated with\n" \
  "public-domain SHA-NI code by Jeffrey Walton (lib/sha1-x86.c,\n" \
  "lib/sha256-x86.c, https://github.com/noloader/SHA-Intrinsics).\n"

/* set while writing to a file, so error() can remove partial output */
static const char *partial_output = NULL;

/* libzpaq calls this on internal errors; zpaq.cpp defines its own */
namespace libzpaq {
void error(const char* msg) {
  fprintf(stderr, "zpq: libzpaq: %s\n", msg);
  if (partial_output) unlink(partial_output);
  exit(1);
}
}

#define SUFFIX ".zpq"
#define DEF_METHOD "4"

/* A bare level digit gets the zpaqf default block size appended:
 * 6 for levels >= 2, else 4 (see zpaq.cpp), plus the per-block method
 * args zpaqf's frontend computes adaptively: redundancy R, content type
 * t, special, info. R is kept at the value zpaqf computes for text/log
 * data (198; measured not to affect the model for any R>=128), while t
 * is sniffed from the input by sniff_type():
 * 1 = text, 2 = x86 exe (enables the E8E9 filter), 0 = binary.
 * info is 255 for text (zpaqf's saturated-counter value) and 0 for
 * binary/exe: info&255 >= 241 selects libzpaq's GPL WBPE model branches
 * (libzpaq.cpp digit-method expansion), which compress binary/exe data
 * 5-13% worse (measured) - keep them off unless the input is text.
 * Levels 0-2 are unaffected (same model branch in libzpaq's digit-method
 * expansion); levels 3-5 improve substantially and match/beat zpaqf's
 * own levels. A full "x..." config or an explicit digit method with
 * args passes through unchanged. */
static const char *norm_method(const char *m, int t) {
  static char buf[24];
  if (m[0] >= '0' && m[0] <= '5' && m[1] == 0) {
    snprintf(buf, sizeof buf, "%c%c,198,%d,0,%d",
             m[0], m[0] >= '2' ? '6' : '4', t, t == 1 ? 255 : 0);
    return buf;
  }
  return m;
}

static const char *progname = "zpq";

static struct {
  bool decompress, tostdout, keep, force, list, test, noname, quiet, verbose;
  int hashAlgo = HASH_SHA1;  // -H switch (branch hash), default sha1
} opt;

static void warnmsg(const char *fmt, ...) {
  if (opt.quiet) return;
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "%s: ", progname);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}

class FileReader: public libzpaq::Reader {
  FILE *f;
  const unsigned char *pre;  /* optional replay prefix (sniffed stdin bytes) */
  size_t plen, ppos;
public:
  FileReader(FILE *f_, const unsigned char *p_ = NULL, size_t n_ = 0)
    : f(f_), pre(p_), plen(n_), ppos(0) {}
  int get() {
    if (ppos < plen) return pre[ppos++];
    return fgetc(f);
  }
  int read(char *buf, int n) {
    int k = 0;
    if (ppos < plen) {
      size_t c = plen - ppos;
      if (c > (size_t)n) c = (size_t)n;
      memcpy(buf, pre + ppos, c);
      ppos += c;
      k = (int)c;
      if (k == n) return k;
    }
    return k + (int)fread(buf + k, 1, (size_t)(n - k), f);
  }
};

class FileWriter: public libzpaq::Writer {
  FILE *f;
public:
  unsigned long long count;
  FileWriter(FILE *f_): f(f_), count(0) {}
  void put(int c) { fputc(c, f); ++count; }
  void write(const char *buf, int n) { fwrite(buf, 1, (size_t)n, f); count += (unsigned)n; }
};

/* discards output but counts it, for -l */
class CountWriter: public libzpaq::Writer {
public:
  unsigned long long n;
  CountWriter(): n(0) {}
  void put(int) { ++n; }
  void write(const char*, int len) { n += (unsigned)len; }
};

/* zpq-local (branch hash): hashes decompressed output for -t verification,
 * one segment at a time (reset() between segments). */
class VerifyWriter: public libzpaq::Writer {
public:
  HashVerifier hv;
  unsigned long long n;
  explicit VerifyWriter(int algo): hv(algo), n(0) {}
  void reset(int algo) { hv.reset(algo); n=0; }
  void put(int c) { const uint8_t b=(uint8_t)c; hv.update(&b, 1); ++n; }
  void write(const char* buf, int len) { hv.update(buf, (size_t)len); n+=(unsigned)len; }
};

/* captures a segment string (file name or comment) */
class NameWriter: public libzpaq::Writer {
  char buf[4096];
public:
  int len;
  NameWriter(): len(0) {}
  void reset() { len = 0; }
  void put(int c) { if (len < (int)sizeof buf - 1) buf[len++] = (char)c; }
  void write(const char *s, int n) { for (int i = 0; i < n; ++i) put(s[i]); }
  const char *name() { buf[len] = 0; return buf; }
};

static void usage(FILE *f) {
  fprintf(f,
    "%s %s (libzpaq) compressor\n"
    "\n"
    "Usage: %s [-cdfhkLlNnqVv] [-m METHOD] [file ...]\n"
    "  -c, --stdout       write to stdout, keep input files\n"
    "  -d, --decompress   decompress\n"
    "  -f, --force        overwrite output files, allow terminal I/O\n"
    "  -h, --help         show this help\n"
    "  -k, --keep         keep input files\n"
    "  -l, --list         list archive contents\n"
    "  -L, --license      display software license\n"
    "  -n, --no-name      do not store the original file name in the archive\n"
    "  -N, --name         store the original file name in the archive (default)\n"
    "  -q, --quiet        suppress warnings\n"
    "  -t, --test         test archive integrity (SHA-1)\n"
    "  -v, --verbose      verbose mode\n"
    "  -V, --version      display version number\n"
    "  -m, --zpaq METHOD  zpaq method: level 0..5 or libzpaq \"x...\" string\n"
    "                     (default -m4)\n"
    "  -H, --hash ALGO     segment checksum: none, sha1 (default), sha256,\n"
    "                     crc32, crc32c, crc64, xxh64\n"
    "\n"
    "With no FILE, or when FILE is -, read standard input.\n",
    progname, ZPQ_VERSION, progname);
}

static unsigned long long list_total_c, list_total_u;
static int list_count;

static void list_row(const char *name, const char *stored,
                     long long csize, unsigned long long usize) {
  if (list_count++ == 0)
    printf("%19s %19s %6s %s\n", "compressed", "uncompressed", "ratio", "uncompressed_name");

  const char *shown = stored && *stored ? stored : (name ? name : "-");
  int len = (int)strlen(shown);
  if (shown == name && len > (int)strlen(SUFFIX) && !strcmp(shown + len - strlen(SUFFIX), SUFFIX))
    len -= (int)strlen(SUFFIX);

  char c[24] = "-", ratio[16] = "-";
  if (csize >= 0) {
    snprintf(c, sizeof c, "%lld", csize);
    snprintf(ratio, sizeof ratio, "%.1f%%",
             usize ? 100.0 * (double)((long long)usize - csize) / (double)usize : 0.0);
    list_total_c += (unsigned long long)csize;
  }
  list_total_u += usize;
  printf("%19s %19llu %6s %.*s\n", c, usize, ratio, len, shown);
}

static void list_totals(void) {
  if (list_count > 1)
    printf("%19llu %19llu %5.1f%% (totals)\n", list_total_c, list_total_u,
           list_total_u ? 100.0 * ((double)list_total_u - (double)list_total_c) / (double)list_total_u : 0.0);
}

/* List one archive: decompress to a counting writer, capture the name. */
static int list_archive(const char *name) {
  FILE *fi = stdin;
  if (name) {
    fi = fopen(name, "rb");
    if (!fi) { perror(name); return 1; }
  }
  setvbuf(fi, NULL, _IOFBF, 1 << 16);

  FileReader r(fi);
  libzpaq::Decompresser d;
  d.setInput(&r);
  CountWriter cw;
  d.setOutput(&cw);
  NameWriter nw;
  char last[4096] = "";
  while (d.findBlock()) {
    for (;;) {
      nw.reset();
      if (!d.findFilename(&nw)) break;
      d.readComment();
      d.decompress();
      d.readSegmentEnd();
      snprintf(last, sizeof last, "%s", nw.name());
    }
  }

  long long csize = -1;
  struct stat st;
  if (fstat(fileno(fi), &st) == 0 && S_ISREG(st.st_mode)) csize = (long long)st.st_size;
  if (fi != stdin) fclose(fi);
  list_row(name, last, csize, cw.n);
  return 0;
}

/* One verification pass over the archive, hashing each segment with
 * `algo`. Returns 0 = all segments verified, 1 = hard failure (already
 * reported), 2 = a segment uses a different algorithm (*detected set;
 * the caller retries with it). zpq-local (branch hash). */
static int test_pass(const char *name, int algo, int *detected) {
  FILE *fi = stdin;
  if (name) {
    fi = fopen(name, "rb");
    if (!fi) { perror(name); return 1; }
  }
  setvbuf(fi, NULL, _IOFBF, 1 << 16);

  FileReader r(fi);
  libzpaq::Decompresser d;
  d.setInput(&r);
  VerifyWriter vw(algo);
  d.setOutput(&vw);
  char segend[33];
  int rc = 0;
  *detected = -1;
  while (d.findBlock()) {
    while (d.findFilename()) {
      d.readComment();
      vw.reset(algo);
      d.decompress();
      d.readSegmentEnd(segend);
      const int segAlgo=(unsigned char)segend[0];
      if (segAlgo==HASH_NONE) {
        fprintf(stderr, "%s: %s: no checksum\n", progname, name ? name : "stdin");
        rc=1;
      }
      else if (segAlgo!=algo) {
        *detected=segAlgo;  // archive uses another algorithm; caller retries
        rc=2;
      }
      else {
        uint8_t digest[32];
        const int len=vw.hv.final(digest);
        if (len!=hashDigestLen(segAlgo) || memcmp(segend+1, digest, len)) {
          fprintf(stderr, "%s: %s: %s mismatch\n", progname, name ? name : "stdin",
                  hashName(segAlgo));
          rc=1;
        }
      }
    }
  }
  if (fi != stdin) fclose(fi);
  return rc;
}

/* Test one archive: decompress and verify each segment's checksum.
 * The algorithm is stored in the segment end marker, which follows the
 * segment data, so the first pass hashes with opt.hashAlgo (default
 * sha1, the stock format) and retries once with the detected algorithm
 * when the archive uses a different one. zpq-local (branch hash). */
static int test_archive(const char *name) {
  int algo=opt.hashAlgo;
  for (int attempt=0; attempt<2; ++attempt) {
    int detected=-1;
    const int rc=test_pass(name, algo, &detected);
    if (rc!=2) {
      if (rc==0 && opt.verbose)
        fprintf(stderr, "%s:\tOK (%s)\n", name ? name : "stdin", hashName(algo));
      return rc;
    }
    if (!name) {  // stdin cannot be rewound for a retry
      fprintf(stderr, "%s: stdin: checksum is %s; re-run with -H %s\n",
              progname, hashName(detected), hashName(detected));
      return 1;
    }
    if (attempt==1) {
      fprintf(stderr, "%s: %s: archive mixes checksum algorithms\n",
              progname, name);
      return 1;
    }
    algo=detected;
    if (opt.verbose)
      fprintf(stderr, "%s: %s: checksum is %s, retrying\n",
              progname, name, hashName(algo));
  }
  return 1;
}

/* Content sniff for the zpaqf content-type method arg t:
 *   2 = x86 code (E8/E9 call/jmp with plausible rel32 targets),
 *   1 = text (almost no control bytes; high bytes allowed for UTF-8),
 *   0 = binary.
 * Reads up to SNIFF_MAX bytes from fi. Regular files are rewound;
 * stdin is consumed, so the caller must replay buf[0..*len) through
 * the reader prefix. */
#define SNIFF_MAX (64 * 1024)
static int sniff_type(FILE *fi, unsigned char *buf, size_t *len) {
  size_t n = fread(buf, 1, SNIFF_MAX, fi);
  *len = n;
  if (fi != stdin) rewind(fi);
  if (n == 0) return 0;
  size_t exe = 0, ctrl = 0;
  for (size_t i = 0; i < n; ++i) {
    unsigned char c = buf[i];
    if ((c < 32 && c != 9 && c != 10 && c != 13) || c == 127) ++ctrl;
    if ((c == 0xE8 || c == 0xE9) && i + 5 <= n) {
      unsigned u = (unsigned)buf[i + 1] | ((unsigned)buf[i + 2] << 8) |
                   ((unsigned)buf[i + 3] << 16) | ((unsigned)buf[i + 4] << 24);
      int rel = (int)u;  /* two's complement on gcc/clang */
      if (rel >= -16777216 && rel <= 16777216) ++exe;  /* |rel32| <= 16 MB */
    }
  }
  if (exe >= 8 && exe * 512 >= n) return 2;
  if (ctrl * 20 <= n) return 1;  /* <=5% control bytes */
  return 0;
}

/* Run one job. Returns 0 ok, 1 failed, 2 output not created. */
static int process(const char *in, const char *out, const char *method_arg) {
  FILE *fi = stdin, *fo = stdout;
  if (in) {
    fi = fopen(in, "rb");
    if (!fi) { perror(in); return 1; }
  }
  if (out) {
    /* "wbx" fails if the file exists, so there is no access()/fopen race */
    fo = fopen(out, opt.force ? "wb" : "wbx");
    if (!fo) {
      if (!opt.force && errno == EEXIST)
        warnmsg("%s already exists; not overwritten (use -f)", out);
      else
        perror(out);
      if (fi != stdin) fclose(fi);
      return 2;  /* output not created; caller must not unlink it */
    }
    partial_output = out;
  }
  setvbuf(fi, NULL, _IOFBF, 1 << 16);
  setvbuf(fo, NULL, _IOFBF, 1 << 16);

  /* Sniff the content type for the method args (compression only).
   * sniff_type() rewinds regular files; stdin is consumed, so its bytes
   * are replayed through the reader prefix. */
  static unsigned char snbuf[SNIFF_MAX];
  size_t sn = 0;
  int t = 0;
  if (!opt.decompress) t = sniff_type(fi, snbuf, &sn);
  FileReader r(fi, fi == stdin ? snbuf : NULL, fi == stdin ? sn : 0);
  FileWriter w(fo);
  struct stat st;
  bool have_st = in && fstat(fileno(fi), &st) == 0 && S_ISREG(st.st_mode);
  /* metadata goes in the segment comment: "mode atime mtime" */
  unsigned out_mode = 0;
  struct timespec out_times[2];
  bool have_meta = false;
  if (opt.decompress) {
    libzpaq::Decompresser d;
    d.setInput(&r);
    d.setOutput(&w);
    NameWriter cw;
    while (d.findBlock()) {
      while (d.findFilename()) {
        cw.reset();
        d.readComment(&cw);
        d.decompress();
        d.readSegmentEnd();
        unsigned m;
        long long as, ms;
        long an, mn;
        /* libzpaq prefixes the comment with the uncompressed size */
        if (sscanf(cw.name(), "%*d %o %lld %ld %lld %ld",
                   &m, &as, &an, &ms, &mn) == 5) {
          out_mode = m;
          out_times[0].tv_sec = (time_t)as;
          out_times[0].tv_nsec = an;
          out_times[1].tv_sec = (time_t)ms;
          out_times[1].tv_nsec = mn;
          have_meta = true;
        }
      }
    }
  } else {
    const char *method = norm_method(method_arg, t);
    if (opt.verbose) {
      fprintf(stderr, "%s: content type t=%d (%s)\n", progname, t,
              t == 2 ? "exe" : t == 1 ? "text" : "binary");
      fprintf(stderr, "%s: method %s\n", progname, method);
      fprintf(stderr, "%s: checksum %s\n", progname, hashName(opt.hashAlgo));
    }
    const char *base = NULL;
    if (in && !opt.noname) {  /* -n: store no name in the archive */
      const char *slash = strrchr(in, '/');
      base = slash ? slash + 1 : in;
    }
    char comment[64] = "";
    if (have_st)
      snprintf(comment, sizeof comment, "%o %lld %ld %lld %ld",
               st.st_mode & 07777,
               (long long)st.st_atim.tv_sec, (long)st.st_atim.tv_nsec,
               (long long)st.st_mtim.tv_sec, (long)st.st_mtim.tv_nsec);
    libzpaq::compress(&r, &w, method, base, comment, opt.hashAlgo);
  }

  long long isize = -1;
  if (have_st) isize = (long long)st.st_size;

  int rc = 0;
  /* fgetc/fread return EOF on error too, so libzpaq sees a read error as
   * end of file; without this check the caller would unlink the original */
  if (ferror(fi)) {
    fprintf(stderr, "%s: %s: read error\n", progname, in ? in : "stdin");
    rc = 1;
  }
  int werr = ferror(fo);  /* check before fclose invalidates the stream */
  int wrc = fo == stdout ? fflush(stdout) : fclose(fo);
  if (werr || wrc != 0) {
    fprintf(stderr, "%s: %s: write error\n", progname, out ? out : "stdout");
    rc = 1;
  }
  if (fi != stdin && fclose(fi) != 0) {
    if (!rc) fprintf(stderr, "%s: %s: read error\n", progname, in);
    rc = 1;
  }
  /* after fclose(fo) so the writes cannot clobber the restored times */
  if (rc == 0 && out && have_meta) {
    chmod(out, out_mode & 07777);
    utimensat(AT_FDCWD, out, out_times, 0);
  }
  partial_output = NULL;
  if (rc == 0 && opt.verbose)
    fprintf(stderr, "%s:\t%lld -> %llu bytes\n", in ? in : "stdin", isize, w.count);
  return rc;
}

int main(int argc, char **argv) {
  const char *method_arg = DEF_METHOD;
  static const struct option lopts[] = {
    {"decompress", no_argument,       0, 'd'},
    {"uncompress", no_argument,       0, 'd'},
    {"stdout",     no_argument,       0, 'c'},
    {"to-stdout",  no_argument,       0, 'c'},
    {"keep",       no_argument,       0, 'k'},
    {"force",      no_argument,       0, 'f'},
    {"list",       no_argument,       0, 'l'},
    {"test",       no_argument,       0, 't'},
    {"license",    no_argument,       0, 'L'},
    {"no-name",    no_argument,       0, 'n'},
    {"name",       no_argument,       0, 'N'},
    {"quiet",      no_argument,       0, 'q'},
    {"verbose",    no_argument,       0, 'v'},
    {"zpaq",       required_argument, 0, 'm'},
    {"hash",       required_argument, 0, 'H'},
    {"help",       no_argument,       0, 'h'},
    {"version",    no_argument,       0, 'V'},
    {0, 0, 0, 0}
  };

  int o;
  while ((o = getopt_long(argc, argv, "cdfhkLlNnqtVvm:H:", lopts, NULL)) != -1) {
    switch (o) {
      case 'c': opt.tostdout = true;  break;
      case 'd': opt.decompress = true; break;
      case 'f': opt.force = true;     break;
      case 'h': usage(stdout); return 0;
      case 'k': opt.keep = true;      break;
      case 'l': opt.list = true;      break;
      case 't': opt.test = true;      break;
      case 'L': printf("%s %s\n%s\n\n%s", progname, ZPQ_VERSION, ZPQ_LICENSE, ZPQ_CREDITS);
                return 0;
      case 'n': opt.noname = true;    break;
      case 'N': opt.noname = false;   break;
      case 'q': opt.quiet = true;     break;
      case 'v': opt.verbose = true;   break;
      case 'V': printf("%s %s\n", progname, ZPQ_VERSION); return 0;
      case 'm': method_arg = optarg; break;
      case 'H': {  // zpq-local (branch hash): segment checksum algorithm
        const char *a = optarg;
        if (!strcmp(a, "none"))        opt.hashAlgo = HASH_NONE;
        else if (!strcmp(a, "sha1"))   opt.hashAlgo = HASH_SHA1;
        else if (!strcmp(a, "sha256")) opt.hashAlgo = HASH_SHA256;
        else if (!strcmp(a, "crc32"))  opt.hashAlgo = HASH_CRC32;
        else if (!strcmp(a, "crc32c")) opt.hashAlgo = HASH_CRC32C;
        else if (!strcmp(a, "crc64"))  opt.hashAlgo = HASH_CRC64;
        else if (!strcmp(a, "xxh64") || !strcmp(a, "xxhash64")) opt.hashAlgo = HASH_XXH64;
        else {
          fprintf(stderr, "%s: unknown hash algorithm '%s' (use none, sha1, sha256, crc32, crc32c, crc64, xxh64)\n",
                  progname, a);
          return 1;
        }
        break;
      }
      default:  usage(stderr); return 1;
    }
  }

#ifdef ZPQ_CHECK_AVX2
  if (!detectAVX2()) {
    fprintf(stderr, "%s: CPU has no AVX2 support (required by the libzpaq JIT)\n",
            progname);
    return 1;
  }
#endif

  if (!opt.force) {
    bool reading = opt.decompress || opt.list || opt.test;
    if (optind == argc && (reading ? isatty(0) : isatty(1))) {
      fprintf(stderr, "%s: compressed data not %s a terminal (use -f)\n",
              progname, reading ? "read from" : "written to");
      return 1;
    }
    if (optind < argc && opt.tostdout && !reading && isatty(1)) {
      fprintf(stderr, "%s: compressed data not written to a terminal "
                      "(use -f)\n", progname);
      return 1;
    }
  }

  if (optind == argc) {  /* no files: stdin -> stdout */
    if (opt.list) return list_archive(NULL);
    if (opt.test) return test_archive(NULL);
    return process(NULL, NULL, method_arg);
  }

  const size_t sl = strlen(SUFFIX);
  int status = 0;
  for (int i = optind; i < argc; ++i) {
    const char *in = argv[i];
    size_t n = strlen(in);

    if (!strcmp(in, "-")) {
      if (!opt.force) {
        bool reading = opt.decompress || opt.list || opt.test;
        if (reading && isatty(0)) {
          fprintf(stderr, "%s: compressed data not read from a terminal "
                  "(use -f)\n", progname);
          status = 1;
          continue;
        }
        if (!reading && isatty(1)) {
          fprintf(stderr, "%s: compressed data not written to a terminal "
                  "(use -f)\n", progname);
          status = 1;
          continue;
        }
      }
      int rc = opt.list ? list_archive(NULL)
               : opt.test ? test_archive(NULL)
               : process(NULL, NULL, method_arg);
      if (rc) status = 1;
      continue;
    }

    if (opt.list) {
      if (list_archive(in)) status = 1;
      continue;
    }
    if (opt.test) {
      if (test_archive(in)) status = 1;
      continue;
    }

    char *out = NULL;
    int has_suffix = n > sl && !strcmp(in + n - sl, SUFFIX);

    if (!opt.tostdout) {
      if (opt.decompress) {
        if (!has_suffix) {
          warnmsg("%s: unknown suffix -- ignored", in);
          status = 1;
          continue;
        }
        out = (char *)malloc(n - sl + 1);
        if (!out) { fprintf(stderr, "%s: out of memory\n", progname); return 1; }
        memcpy(out, in, n - sl);
        out[n - sl] = 0;
      } else {
        if (has_suffix) {
          warnmsg("%s already has %s suffix -- unchanged", in, SUFFIX);
          status = 1;
          continue;
        }
        out = (char *)malloc(n + sl + 1);
        if (!out) { fprintf(stderr, "%s: out of memory\n", progname); return 1; }
        memcpy(out, in, n);
        memcpy(out + n, SUFFIX, sl + 1);
      }
    }

    int rc = process(in, out, method_arg);
    if (out) {
      if (rc == 1)                     unlink(out);  /* no partial output */
      else if (rc == 0 && !opt.keep)   unlink(in);   /* success: drop the input */
      free(out);
    }
    if (rc) status = 1;
  }
  if (opt.list) list_totals();
  return status;
}
