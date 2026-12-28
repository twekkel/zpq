/* lxf.h - lxf pre-transform: LZP token stream + ZPAQL pcomp decoder.
 *
 * Written from scratch for zpq (2026). Unlicense (public domain):
 * https://unlicense.org/
 *
 * Provenance: original implementation, no third-party code copied.
 * Algorithm-level inspiration from LZP pre-transforms (fading-hash
 * matching, literal-bitmap chunk coding); the fading hash h = h*M + c
 * also appears in zpaq's own public-domain method language ("a" command).
 *
 * Format (params baked into the decoder program, no stream header):
 *   repeating chunks: [32-byte literal bitmap, LSB first][tokens][EOC]
 *   present byte values are literals; absent values ascending are codes:
 *     rank 0      = EOC (end of chunk)
 *     rank 1..K-2 = match length 2+rank-1 (short, maxShort = K-1)
 *     rank K-1    = LONG: match length maxShort + ULEB128 excess
 *   K = absent count (>= 16; encoder caps distinct bytes at 240/chunk).
 *   MINMATCH is fixed at 2: the literal marker 255 requires maxShort
 *   (= K-1) <= 254, which holds for any K <= 255 only when MINMATCH = 2.
 *   Matcher: fading hash h = h*M+c (mod 2^32), table of 2^H absolute
 *   positions, ring window of 2^W bytes; the table spans chunks.
 *
 * Method string: transform id 15, args[2]=M args[3]=H args[4]=W
 * args[5]=chunkLog, e.g. "x4,15,192,18,24,22" + CM commands for tokens.
 * Composite methods: "xN,16,M,H,W,C;<LZ77-method>" and
 * "xN,17,M,H,W,C;<filter-free-LZMA-method>".
 */
#ifndef LXF_H
#define LXF_H

#include <string>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <stdint.h>

/* Tuned CM model commands for the token stream, appended to the lxf method
 * prefix by the auto-selected form (see README). */
static inline const char *lxf_chain() {
  return "w2,65,26,223,191,0c0,1010,255i1c256ci1,1,1,1,1,2am10,4,1m16ts19t0";
}

struct LxfParams {
  int M;        /* hash multiplier, default 192 (effective order 6) */
  int H;        /* log2 hash table entries, default 18 */
  int W;        /* log2 ring window bytes, default 24 */
  int chunkLog; /* log2 chunk size, default 22 (encoder only) */
};

/* Method args: args[2]=M, args[3]=H, args[4]=W, args[5]=chunkLog (0=default) */
static inline LxfParams lxf_params(const int args[]) {
  LxfParams p;
  p.M = args[2] > 0 ? args[2] : 192;
  p.H = args[3] > 0 ? args[3] : 18;
  p.W = args[4] > 0 ? args[4] : 24;
  p.chunkLog = args[5] > 0 ? args[5] : 22;
  /* zpq-local (hardening): out-of-range values are errors, not silent
   * substitutions of the defaults (M=999 used to become 192 unnoticed).
   * 0 remains the documented default selector; every internal caller
   * (auto-lxf prefix, sniff, composites with default fields) passes 0
   * or in-range values, so only user-typed method strings can trip this. */
  if (p.M < 2 || p.M > 255) libzpaq::error("invalid lxf M");
  if (p.H < 8 || p.H > 24) libzpaq::error("invalid lxf H");
  if (p.W < 10 || p.W > 26) libzpaq::error("invalid lxf W");
  if (p.chunkLog < 12 || p.chunkLog > 26) libzpaq::error("invalid lxf chunk");
  return p;
}

/* Auto-lxf only: reduce W for small blocks to the smallest allowed window
 * covering n bytes, without raising the caller's maximum. The caller must
 * use the returned params for both encoding and the block config. If W is
 * reduced, the ring still covers the whole block, so the token stream is
 * unchanged. */
static inline LxfParams lxf_cap_window(LxfParams p, size_t n) {
  int w = 10;
  while (w < p.W && ((size_t)1 << w) < n) ++w;
  p.W = w;
  return p;
}




/* Auto-lxf request forms (ported from the lxf branch; policy bounds are
 * inlined here - the lxf branch keeps them in selector.h):
 * bare digit levels '1'..'3' and the trailing-'l' marker on an expanded
 * digit method request per-block lxf consideration. */
#define LXF_AUTO_SUFFIX "l"

static inline bool lxf_auto_level(char level) {
  return level >= '1' && level <= '3';
}

static inline bool lxf_auto_requested(const char *method) {
  size_t n = method ? strlen(method) : 0;
  return n > 1 && lxf_auto_level(method[0]) &&
         method[n - 1] == LXF_AUTO_SUFFIX[0];
}

/* Build an auto-selected method prefix. All zero args select the normal lxf
 * defaults; only W is adapted to the actual block size. */
static inline std::string lxf_auto_prefix(int transform, int blockLog, size_t n) {
  int args[9] = {0};
  LxfParams p = lxf_cap_window(lxf_params(args), n);
  char buf[96];
  snprintf(buf, sizeof buf, "x%d,%d,%d,%d,%d,%d",
           blockLog, transform, p.M, p.H, p.W, p.chunkLog);
  return std::string(buf);
}

static inline std::string lxf_auto_method(int blockLog, size_t n) {
  return lxf_auto_prefix(15, blockLog, n) + lxf_chain();
}

/* Composite methods retain the ordinary expanded method after the semicolon
 * so any encoder-side failure can restore that exact fallback. */
static inline std::string lxf_auto_composite_method(int transform, int blockLog,
                                                     size_t n,
                                                     const std::string& base) {
  return lxf_auto_prefix(transform, blockLog, n) + ";" + base;
}

/* dst capacity needed: matches never expand, overhead is 33 bytes/chunk.
 * Chunks can be cut short by the 240-distinct cap (min chunk 241 bytes),
 * so bound with the worst-case chunk count, not the nominal chunk size. */
static inline size_t lxf_bound(size_t n, LxfParams p) {
  (void)p;
  return n + 33 * ((n + 240) / 241 + 1) + 64;
}

struct LxfEnc {
  const unsigned char *src;
  unsigned char *dst;
  size_t dlen, cap;
  uint32_t *tab;       /* 2^H entries: absolute positions */
  unsigned char *ring; /* 2^W window */
  uint32_t hh, pos, maskH, maskW;
  int M;
  bool overflow;
};

static inline void lxf_upd(LxfEnc *e, int c) {
  e->tab[e->hh & e->maskH] = e->pos;
  e->hh = e->hh * (uint32_t)e->M + (uint32_t)c;
  e->ring[e->pos & e->maskW] = (unsigned char)c;
  e->pos++;
}

/* match length at src[i] against ref; overlap-aware (k>=d compares src) */
static inline size_t lxf_matchlen(LxfEnc *e, size_t i, size_t limit, uint32_t ref) {
  uint32_t d = e->pos - ref;
  size_t k = 0;
  while (k < limit && k < d && e->src[i + k] == e->ring[(ref + k) & e->maskW]) k++;
  while (k < limit && e->src[i + k] == e->src[i + k - d]) k++;
  return k;
}

static inline void lxf_put(LxfEnc *e, int c) {
  if (e->dlen >= e->cap) { e->overflow = true; return; }
  e->dst[e->dlen++] = (unsigned char)c;
}

static inline void lxf_uleb128(LxfEnc *e, uint32_t v) {
  while (v >= 128) { lxf_put(e, (v & 127) | 128); v >>= 7; }
  lxf_put(e, (int)v);
}

/* Encode src[0..n) into caller-owned, zero-initialized tab/ring storage.
 * dst has cap bytes. Returns false on invalid arguments or output overflow;
 * on success, stores the token-byte count in *outlen. */
static inline bool lxf_encode_into(const unsigned char *src, size_t n,
                         unsigned char *dst, size_t cap, LxfParams p,
                         uint32_t *tab, unsigned char *ring, size_t *outlen) {
  if (outlen) *outlen = 0;
  if (!outlen || (!src && n) || (!dst && cap) || !tab || !ring) return false;
  LxfEnc e;
  e.src = src; e.dst = dst; e.dlen = 0; e.cap = cap; e.overflow = false;
  e.hh = 0; e.pos = 0; e.M = p.M;
  e.maskH = (1u << p.H) - 1; e.maskW = (1u << p.W) - 1;
  e.tab = tab; e.ring = ring;
  size_t chunk = (size_t)1 << p.chunkLog, i = 0;
  while (i < n) {
    /* chunk extent: cap by chunk size and by distinct-byte alphabet */
    unsigned char seen[256] = {0};
    int distinct = 0;
    size_t cend = i, limit = i + chunk < n ? i + chunk : n;
    while (cend < limit) {
      int c = src[cend];
      if (!seen[c]) {
        if (distinct == 240) break;  /* keep >= 16 absent codes */
        seen[c] = 1; distinct++;
      }
      cend++;
    }
    int K = 256 - distinct, maxShort = K - 1;  /* MINMATCH = 2 */
    int absent[256], na = 0;
    for (int b = 0; b < 256; b++) if (!seen[b]) absent[na++] = b;
    for (int b = 0; b < 32; b++) {           /* literal bitmap */
      int byte = 0;
      for (int j = 0; j < 8; j++) if (seen[b * 8 + j]) byte |= 1 << j;
      lxf_put(&e, byte);
    }
    while (i < cend) {                        /* tokens */
      int c = src[i];
      uint32_t ref = e.tab[e.hh & e.maskH];
      size_t len = 0;
      if (ref != e.pos && e.pos - ref <= (1u << p.W) &&
          e.ring[ref & e.maskW] == (unsigned char)c) {
        size_t lim = cend - i;
        if (lim > (size_t)1 << p.W) lim = (size_t)1 << p.W;
        len = lxf_matchlen(&e, i, lim, ref);
      }
      if (len < 2) { lxf_put(&e, c); lxf_upd(&e, c); i++; continue; }
      if ((int)len <= maxShort) lxf_put(&e, absent[len - 1]);
      else { lxf_put(&e, absent[K - 1]); lxf_uleb128(&e, (uint32_t)len - (uint32_t)maxShort); }
      for (size_t k = 0; k < len; k++) lxf_upd(&e, src[i + k]);
      i += len;
    }
    lxf_put(&e, absent[0]);                  /* EOC */
  }
  if (e.overflow) return false;
  *outlen = e.dlen;
  return true;
}

/* Allocating convenience wrapper for sniffers and other simple callers.
 * The Reader path uses lxf_encode_into() with RAII-owned workspaces. */
static inline bool lxf_encode(const unsigned char *src, size_t n,
                         unsigned char *dst, size_t cap, LxfParams p,
                         size_t *outlen) {
  uint32_t *tab = (uint32_t *)calloc(1u << p.H, sizeof(uint32_t));
  unsigned char *ring = (unsigned char *)calloc(1u << p.W, 1);
  if (!tab || !ring) {
    free(tab); free(ring);
    if (outlen) *outlen = 0;
    return false;
  }
  bool ok = lxf_encode_into(src, n, dst, cap, p, tab, ring, outlen);
  free(tab); free(ring);
  return ok;
}

/* Cheap content score for the per-block selector and simple callers.
 * 101 means too small or that encoding failed; lower scores favor lxf. */
static inline int lxf_score_sample(const unsigned char *buf, size_t n) {
  if (n < 256) return 101;
  LxfParams p;
  p.M = 192; p.H = 14; p.W = 16; p.chunkLog = 16;
  size_t cap = lxf_bound(n, p);
  unsigned char *dst = (unsigned char *)malloc(cap);
  if (!dst) return 101;
  size_t tok = 0;
  if (!lxf_encode(buf, n, dst, cap, p, &tok)) { free(dst); return 101; }
  free(dst);
  return (int)(tok * 100 / n);
}

static inline std::string lxf_itos(int v) {
  char b[16];
  snprintf(b, sizeof b, "%d", v);
  return std::string(b);
}

/* ZPAQL pcomp decoder program for the format above (without the
 * "pcomp cmd;" line and the final "end"). Baked params: M, H.
 * Decoder VM memory: ph = H+1 h-words (table 2^H + lengths[256] at
 * offset 2^H), pm = W bytes (ring, auto-wraps via *b or *c). */
static inline std::string lxf_pcomp(LxfParams p) {
  const std::string SH = "a<<= " + lxf_itos(32 - p.H) + "  a>>= " + lxf_itos(32 - p.H);
  const std::string MU = "a*= " + lxf_itos(p.M);
  std::string s;
  s += "  r=a 15\n"                                   /* save input byte */
       "  a=r 11  a== 0  if\n"                        /* init lengths base 2^H */
       "    a= 1  a<<= " + lxf_itos(p.H) + "  r=a 11\n"
       "  endif\n"
       "  a=r 15  a+= 1  a== 0  if\n"                 /* EOS: a == -1 */
       "    halt\n"
       "  endif\n"
       "  a=r 1  a== 0  ifl\n"                        /* state 0: bitmap byte */
       "    a=r 15  b=a\n"
       "    a= 0  r=a 14\n"
       "    do\n"
       "      a=b  c=r 14  a>>=c  a&= 1\n"
       "      a== 0  if\n"                            /* absent byte */
       "        a=r 3  a== 0  if\n"
       "          a= 0  r=a 13\n"                     /* rank 0 = EOC */
       "        else\n"
       "          a=r 3  a+= 1  r=a 13\n"             /* short len = rank+1 (MM=2) */
       "        endif\n"
       "        a=r 2  a<<= 3  c=r 14  a+=c  c=a\n"  /* idx = (r2<<3)+r14 */
       "        a=r 11  a+=c  d=a\n"
       "        a=r 13  *d=a\n"
       "        a=r 3  a+= 1  r=a 3\n"
       "        a=r 2  a<<= 3  c=r 14  a+=c  r=a 4\n" /* last absent idx */
       "      else\n"                                 /* present byte = literal */
       "        a=r 2  a<<= 3  c=r 14  a+=c  c=a\n"
       "        a=r 11  a+=c  d=a\n"
       "        a= 255  *d=a\n"
       "      endif\n"
       "      a=r 14  a+= 1  r=a 14\n"
       "      a=r 14  a== 8\n"
       "    until\n"
       "    a= 0  r=a 14\n"
       "    a=r 2  a+= 1  r=a 2\n"
       "    a=r 2  a== 32  if\n"                      /* chunk header complete */
       "      a=r 11  c=r 4  a+=c  d=a\n"
       "      a= 1  *d=a\n"                           /* last absent = LONG */
       "      a=r 3  a-= 1  r=a 5\n"                  /* maxShort = K-1 */
       "      a= 1  r=a 1\n"                          /* state = token */
       "      a=r 12  d=a\n"                          /* restore pos */
       "      a= 0  r=a 2  r=a 3  r=a 4\n"
       "    endif\n"
       "    halt\n"
       "  endif\n"
       "  a=r 1  a== 1  ifl\n"                        /* state 1: token */
       "    a=r 15  b=a  a=d  r=a 12\n"
       "    a=r 11  a+=b  d=a  a=*d\n"                /* v = lengths[token] */
       "    c=a  a=r 12  d=a  a=c\n"
       "    a== 255  if\n"                            /* literal */
       "      a=b  out\n"
       "      a=r 0  " + SH + "\n"
       "      d<>a  *d=a  d<>a\n"                     /* table[h] = pos */
       "      a=r 0  " + MU + "  a+=b  r=a 0\n"       /* h = h*M + byte */
       "      c=d  *c=b\n"                            /* ring[pos] = byte */
       "      d++\n"
       "      halt\n"
       "    endif\n"
       "    a== 0  if\n"                              /* EOC -> bitmap */
       "      a= 0  r=a 1  r=a 2  r=a 3  r=a 4  r=a 14\n"
       "      a=d  r=a 12\n"
       "      halt\n"
       "    endif\n"
       "    a== 1  if\n"                              /* LONG -> varint */
       "      a= 2  r=a 1\n"
       "      a= 0  r=a 6  r=a 7\n"
       "      halt\n"
       "    endif\n"
       "    b=a\n"                                    /* short match: a = len */
       "    c=d\n"
       "    a=r 0  " + SH + "\n"
       "    d=a  a=*d\n"                              /* ref = table[h] */
       "    d=a  a=c  a-=d  r=a 9\n"                  /* dist = pos - ref */
       "    a=c  a+=b  r=a 10\n"                      /* end = pos + len */
       "    d=c\n"
       "  endif\n"
       "  a=r 1  a== 2  ifl\n"                        /* state 2: varint byte */
       "    a=r 15  c=a\n"
       "    a&= 127\n"
       "    b=r 7  a<<=b\n"
       "    b=r 6  a+=b  r=a 6\n"                     /* excess += (e&127)<<shift */
       "    a=r 7  a+= 7  r=a 7\n"
       "    a=c  a&= 128  a== 0  if\n"                /* last varint byte */
       "      a=r 5  b=r 6  a+=b\n"                   /* len = maxShort + excess */
       "      c=a  a= 1  r=a 1  a=c\n"                /* state = token */
       "      b=a\n"
       "      c=d\n"
       "      a=r 0  " + SH + "\n"
       "      d=a  a=*d\n"
       "      d=a  a=c  a-=d  r=a 9\n"
       "      a=c  a+=b  r=a 10\n"
       "      d=c\n"
       "    else\n"
       "      halt\n"
       "    endif\n"
       "  endif\n"
       "  do\n"                                       /* copy loop (fall-through) */
       "    a=d  b=r 9  a-=b  b=a  a=*b\n"            /* byte = ring[pos-dist] */
       "    out\n"
       "    b=a\n"
       "    a=r 0  " + SH + "\n"
       "    d<>a  *d=a  d<>a\n"
       "    a=r 0  " + MU + "  a+=b  r=a 0\n"
       "    c=d  *c=b\n"
       "    d++\n"
       "    a=r 10  a==d\n"
       "  until\n"
       "  halt\n";
  return s;
}

static inline std::string lxf_pcomp_buffered(LxfParams p, bool clearHash=false,
                                              bool withRingBase=false) {
  const std::string SH = "a<<= " + lxf_itos(32 - p.H) + "  a>>= " + lxf_itos(32 - p.H);
  const std::string MU = "a*= " + lxf_itos(p.M);
  const std::string RB = withRingBase ? "  c=r 23  a+=c" : "";
  std::string s;
  s += "  a= 1  a<<= " + lxf_itos(p.H) + "  r=a 11\n" /* lengths base */
       "  a= 1  a<<= " + lxf_itos(p.W) + "  a-= 1  r=a 20\n" /* ring mask */
       "  a= 0  r=a 0  r=a 1  r=a 2  r=a 3  r=a 4  r=a 5\n"
       "  r=a 6  r=a 7  r=a 9  r=a 10  r=a 12  r=a 13  r=a 14  r=a 15\n"
       "  d= 0\n";
  if (clearHash) {
    s += "  a= 1  a<<= " + lxf_itos(p.H) + "  r=a 24\n"
         "  d= 0\n"
         "  do\n"
         "    a= 0  *d=a\n"
         "    d++\n"
         "    a=d  b=r 24  a==b\n"
         "  until\n"
         "  d= 0\n";
  }
  s += "  do\n"
       "    a=r 1  r=a 18\n"                         /* dispatch state */
       "    a=r 18  a== 3  ifl\n"                   /* copy a match */
       "      a=r 12  d=a\n"
       "      do\n"
       "        a=d  b=r 9  a-=b  c=r 20  a&=c" + RB + "  b=a  a=*b\n"
       "        out\n"
       "        b=a\n"
       "        a=r 0  " + SH + "\n"
       "        d<>a  *d=a  d<>a\n"                 /* table[h] = pos */
       "        a=r 0  " + MU + "  a+=b  r=a 0\n"
       "        a=d  c=r 20  a&=c" + RB + "  c=a  *c=b\n"     /* ring[pos] = byte */
       "        d++\n"
       "        a=r 10  a==d\n"
       "      until\n"
       "      a=d  r=a 12\n"
       "      a= 1  r=a 1\n"
       "    endif\n"
       "    a=r 18  a== 3  ifnotl\n"                /* otherwise read one byte */
       "      a=r 17  b=r 16  a==b  if\n"
       "        halt\n"
       "      endif\n"
       "      b=r 17  a=*b  r=a 15\n"
       "      a=r 17  a+= 1  r=a 17\n"
       "      a=r 1  r=a 18\n"
       /* State 0: literal bitmap byte. */
       "      a=r 18  a== 0  ifl\n"
       "        a=r 15  b=a\n"
       "        a= 0  r=a 14\n"
       "        do\n"
       "          a=b  c=r 14  a>>=c  a&= 1\n"
       "          a== 0  ifl\n"                       /* absent byte */
       "            a=r 3  a== 0  if\n"
       "              a= 0  r=a 13\n"
       "            else\n"
       "              a=r 3  a+= 1  r=a 13\n"
       "            endif\n"
       "            a=r 2  a<<= 3  c=r 14  a+=c  c=a\n"
       "            a=r 11  a+=c  d=a\n"
       "            a=r 13  *d=a\n"
       "            a=r 3  a+= 1  r=a 3\n"
       "            a=r 2  a<<= 3  c=r 14  a+=c  r=a 4\n"
       "          elsel\n"                            /* present literal */
       "            a=r 2  a<<= 3  c=r 14  a+=c  c=a\n"
       "            a=r 11  a+=c  d=a\n"
       "            a= 255  *d=a\n"
       "          endif\n"
       "          a=r 14  a+= 1  r=a 14\n"
       "          a=r 14  a== 8\n"
       "        until\n"
       "        a= 0  r=a 14\n"
       "        a=r 2  a+= 1  r=a 2\n"
       "        a=r 2  a== 32  ifl\n"
       "          a=r 11  c=r 4  a+=c  d=a\n"
       "          a= 1  *d=a\n"                       /* LONG marker */
       "          a=r 3  a-= 1  r=a 5\n"             /* maxShort */
       "          a= 1  r=a 1\n"
       "          a=r 12  d=a\n"
       "          a= 0  r=a 2  r=a 3  r=a 4\n"
       "        endif\n"
       "      endif\n"
       /* State 1: token byte. */
       "      a=r 18  a== 1  ifl\n"
       "        a=r 15  b=a\n"
       "        a=r 12  d=a\n"
       "        a=r 11  a+=b  d=a  a=*d\n"           /* lengths[token] */
       "        c=a  a=r 12  d=a  a=c  r=a 19\n"
       "        a=r 19  a== 255  ifl\n"              /* literal */
       "          a=b  out\n"
       "          a=r 0  " + SH + "\n"
       "          d<>a  *d=a  d<>a\n"
       "          a=r 0  " + MU + "  a+=b  r=a 0\n"
       "          a=d  c=r 20  a&=c" + RB + "  c=a  *c=b\n"
       "          d++\n"
       "          a=d  r=a 12\n"
       "        endif\n"
       "        a=r 19  a== 0  ifl\n"                /* EOC */
       "          a= 0  r=a 1  r=a 2  r=a 3  r=a 4  r=a 14\n"
       "          a=r 12  d=a\n"
       "        endif\n"
       "        a=r 19  a== 1  ifl\n"                /* LONG -> varint */
       "          a= 2  r=a 1\n"
       "          a= 0  r=a 6  r=a 7\n"
       "          a=r 12  d=a\n"
       "        endif\n"
       "        a=r 19  a> 1  ifl\n"                 /* short match, not literal */
       "          a=r 19  a== 255  ifnotl\n"
       "            b=r 19\n"
       "            a=r 12  d=a  c=d\n"
       "            a=r 0  " + SH + "\n"
       "            d=a  a=*d\n"                     /* ref = table[h] */
       "            d=a  a=c  a-=d  r=a 9\n"         /* distance */
       "            a=c  a+=b  r=a 10\n"             /* end = pos+len */
       "            d=c\n"
       "            a= 3  r=a 1\n"
       "          endif\n"
       "        endif\n"
       "      endif\n"
       /* State 2: ULEB128 match-length excess. */
       "      a=r 18  a== 2  ifl\n"
       "        a=r 15  c=a\n"
       "        a&= 127\n"
       "        b=r 7  a<<=b\n"
       "        b=r 6  a+=b  r=a 6\n"
       "        a=r 7  a+= 7  r=a 7\n"
       "        a=c  a&= 128  a== 0  ifl\n"          /* last varint byte */
       "          a=r 5  b=r 6  a+=b\n"
       "          b=a\n"
       "          a=r 12  d=a  c=d\n"
       "          a=r 0  " + SH + "\n"
       "          d=a  a=*d\n"
       "          d=a  a=c  a-=d  r=a 9\n"
       "          a=c  a+=b  r=a 10\n"
       "          d=c\n"
       "          a= 3  r=a 1\n"
       "        endif\n"
       "      endif\n"
       "    endif\n"
       "  forever\n";
  return s;
}

#endif /* LXF_H */
