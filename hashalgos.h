// hashalgos.h - zpq-local (branch hash): selectable segment checksums.
// Public domain (same as zpq.cpp). Shared by lib/libzpaq.cpp (compress
// side, single-shot over the input block) and zpq.cpp (-t verify side,
// streaming over decompressed output).
//
// On-disk format (segment end marker, after the 4 zero bytes):
//   254                          = no checksum   (stock ZPAQ)
//   253 + 20 bytes               = SHA-1         (stock ZPAQ)
//   251 + 4 bytes                = CRC-32        (zpq extension, branch hash)
//   250 + 4 bytes                = CRC-32C       (zpq extension)
//   249 + 8 bytes                = CRC-64/XZ     (zpq extension)
//   248 + 8 bytes                = xxHash64      (zpq extension)
//   247 + 32 bytes               = SHA-256       (zpq extension)
// Each extension algorithm has its own unique marker (numbering down from
// 251); stock tools reject them cleanly with "missing end of segment
// marker". Digests are big-endian.
//
// Algorithms: none, sha1 (20B), sha256 (32B), crc32 (4B, IEEE),
// crc32c (4B, Castagnoli), crc64 (8B, CRC-64/XZ as used by xz),
// xxh64 (8B, xxHash64 seed 0, as used by zstd).

#ifndef ZPQ_HASHALGOS_H
#define ZPQ_HASHALGOS_H

#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include "libzpaq.h"  // HashAlgo enum, SHA1/SHA256 classes

// The HashAlgo enumerators live in namespace libzpaq; pull them into scope
// (this header is included at global scope by libzpaq.cpp and zpq.cpp).
using libzpaq::HASH_NONE;
using libzpaq::HASH_SHA1;
using libzpaq::HASH_SHA256;
using libzpaq::HASH_CRC32;
using libzpaq::HASH_CRC32C;
using libzpaq::HASH_CRC64;
using libzpaq::HASH_XXH64;

// Digest length in bytes for an algorithm (0 for HASH_NONE/unknown).
inline int hashDigestLen(int algo) {
  switch (algo) {
    case HASH_SHA1: return 20;
    case HASH_SHA256: return 32;
    case HASH_CRC32: case HASH_CRC32C: return 4;
    case HASH_CRC64: case HASH_XXH64: return 8;
    default: return 0;
  }
}

// zpq-local (branch hash): on-disk segment-end marker for an algorithm.
// Unique marker per extension algorithm, numbering down from 251.
// Returns 0 for HASH_NONE/HASH_SHA1 (they use the stock markers 254/253).
inline int hashMarker(int algo) {
  switch (algo) {
    case HASH_CRC32:  return 251;
    case HASH_CRC32C: return 250;
    case HASH_CRC64:  return 249;
    case HASH_XXH64:  return 248;
    case HASH_SHA256: return 247;
    default: return 0;
  }
}

// Inverse of hashMarker(): HashAlgo value for an extension marker,
// -1 if the marker is not a known extension marker.
inline int hashAlgoFromMarker(int marker) {
  switch (marker) {
    case 251: return HASH_CRC32;
    case 250: return HASH_CRC32C;
    case 249: return HASH_CRC64;
    case 248: return HASH_XXH64;
    case 247: return HASH_SHA256;
    default: return -1;
  }
}

// Algorithm name for messages.
inline const char* hashName(int algo) {
  switch (algo) {
    case HASH_NONE: return "none";
    case HASH_SHA1: return "sha1";
    case HASH_SHA256: return "sha256";
    case HASH_CRC32: return "crc32";
    case HASH_CRC32C: return "crc32c";
    case HASH_CRC64: return "crc64";
    case HASH_XXH64: return "xxh64";
    default: return "?";
  }
}

inline void putBE32(uint8_t* out, uint32_t v) {
  out[0]=(uint8_t)(v>>24); out[1]=(uint8_t)(v>>16);
  out[2]=(uint8_t)(v>>8);  out[3]=(uint8_t)v;
}
inline void putBE64(uint8_t* out, uint64_t v) {
  for (int i=0; i<8; ++i) out[i]=(uint8_t)(v>>(56-8*i));
}

// ---- CRC tables (reflected, generated once; magic statics are thread-safe) ----

struct Crc32Table {
  uint32_t t[256];
  explicit Crc32Table(uint32_t poly) {
    for (int i=0; i<256; ++i) {
      uint32_t c=(uint32_t)i;
      for (int k=0; k<8; ++k) c = (c&1) ? (c>>1)^poly : c>>1;
      t[i]=c;
    }
  }
};
inline const uint32_t* crc32Tab()  { static const Crc32Table t(0xEDB88320u); return t.t; }  // IEEE
inline const uint32_t* crc32cTab() { static const Crc32Table t(0x82F63B78u); return t.t; }  // Castagnoli

struct Crc64Table {
  uint64_t t[256];
  explicit Crc64Table(uint64_t poly) {
    for (int i=0; i<256; ++i) {
      uint64_t c=(uint64_t)i;
      for (int k=0; k<8; ++k) c = (c&1) ? (c>>1)^poly : c>>1;
      t[i]=c;
    }
  }
};
// CRC-64/XZ: reflected ECMA-182 polynomial, init/xorout all ones (as in xz).
inline const uint64_t* crc64Tab() { static const Crc64Table t(0xC96C5795D7870F42ull); return t.t; }

// ---- xxHash64 (seed 0), streaming ----

struct Xxh64 {
  uint64_t v1, v2, v3, v4, total;
  uint8_t buf[32];
  size_t bufLen;

  Xxh64() { reset(); }
  void reset() {
    v1=0x9E3779B185EBCA87ull+0xC2B2AE3D27D4EB4Full;  // seed+P1+P2
    v2=0xC2B2AE3D27D4EB4Full;                        // seed+P2
    v3=0;                                            // seed
    v4=0-0x9E3779B185EBCA87ull;                      // seed-P1
    total=0; bufLen=0;
  }
  static uint64_t rotl(uint64_t x, int r) { return (x<<r)|(x>>(64-r)); }
  static uint64_t round(uint64_t acc, uint64_t input) {
    acc+=input*0xC2B2AE3D27D4EB4Full;
    acc=rotl(acc, 31);
    acc*=0x9E3779B185EBCA87ull;
    return acc;
  }
  static uint64_t mergeRound(uint64_t h, uint64_t v) {
    v=round(0, v);
    h^=v;
    h=h*0x9E3779B185EBCA87ull+0x85EBCA77C2B2AE63ull;
    return h;
  }
  static uint64_t get64(const uint8_t* p) {  // little-endian load
    uint64_t v=0;
    for (int i=7; i>=0; --i) v=(v<<8)|p[i];
    return v;
  }
  static uint32_t get32(const uint8_t* p) {
    uint32_t v=0;
    for (int i=3; i>=0; --i) v=(v<<8)|p[i];
    return v;
  }
  void update(const void* data, size_t n) {
    const uint8_t* p=(const uint8_t*)data;
    total+=n;
    if (bufLen+n<32) { memcpy(buf+bufLen, p, n); bufLen+=n; return; }
    if (bufLen) {
      const size_t need=32-bufLen;
      memcpy(buf+bufLen, p, need);
      v1=round(v1, get64(buf));    v2=round(v2, get64(buf+8));
      v3=round(v3, get64(buf+16)); v4=round(v4, get64(buf+24));
      p+=need; n-=need; bufLen=0;
    }
    while (n>=32) {
      v1=round(v1, get64(p));    v2=round(v2, get64(p+8));
      v3=round(v3, get64(p+16)); v4=round(v4, get64(p+24));
      p+=32; n-=32;
    }
    if (n) { memcpy(buf, p, n); bufLen=n; }
  }
  uint64_t final() const {
    uint64_t h;
    if (total>=32) {
      h=rotl(v1, 1)+rotl(v2, 7)+rotl(v3, 12)+rotl(v4, 18);
      h=mergeRound(h, v1); h=mergeRound(h, v2);
      h=mergeRound(h, v3); h=mergeRound(h, v4);
    }
    else
      h=0x27D4EB2F165667C5ull;  // seed+PRIME5
    h+=total;
    const uint8_t* p=buf;
    size_t n=bufLen;
    while (n>=8) {
      h^=round(0, get64(p));
      h=rotl(h, 27)*0x9E3779B185EBCA87ull+0x85EBCA77C2B2AE63ull;
      p+=8; n-=8;
    }
    if (n>=4) {
      h^=(uint64_t)get32(p)*0x9E3779B185EBCA87ull;
      h=rotl(h, 23)*0xC2B2AE3D27D4EB4Full+0x165667B19E3779F9ull;
      p+=4; n-=4;
    }
    while (n) {
      h^=(uint64_t)(*p)*0x27D4EB2F165667C5ull;
      h=rotl(h, 11)*0x9E3779B185EBCA87ull;
      ++p; --n;
    }
    h^=h>>33; h*=0xC2B2AE3D27D4EB4Full;
    h^=h>>29; h*=0x165667B19E3779F9ull;
    h^=h>>32;
    return h;
  }
};

// ---- generic streaming verifier over all algorithms ----

struct HashVerifier {
  int algo;
  libzpaq::SHA1 sha1;
  libzpaq::SHA256 sha256;
  uint32_t c32;
  const uint32_t* tab32;
  uint64_t c64;
  const uint64_t* tab64;
  Xxh64 xxh;

  explicit HashVerifier(int a) { reset(a); }

  void reset(int a) {
    algo=a;
    sha1=libzpaq::SHA1();
    sha256=libzpaq::SHA256();
    c32=0xFFFFFFFFu; tab32=0;
    c64=~0ull;       tab64=0;
    switch (algo) {
      case HASH_CRC32:  tab32=crc32Tab();  break;
      case HASH_CRC32C: tab32=crc32cTab(); break;
      case HASH_CRC64:  tab64=crc64Tab();  break;
      case HASH_XXH64:  xxh.reset();       break;
      default: break;
    }
  }

  void update(const void* p, size_t n) {
    switch (algo) {
      case HASH_SHA1:   sha1.write((const char*)p, (int64_t)n); break;
      case HASH_SHA256: sha256.write((const char*)p, (int64_t)n); break;
      case HASH_CRC32: case HASH_CRC32C: {
        const uint8_t* b=(const uint8_t*)p;
        uint32_t c=c32;
        for (size_t i=0; i<n; ++i) c=tab32[(c^b[i])&0xFF]^(c>>8);
        c32=c;
        break;
      }
      case HASH_CRC64: {
        const uint8_t* b=(const uint8_t*)p;
        uint64_t c=c64;
        for (size_t i=0; i<n; ++i) c=tab64[(c^b[i])&0xFF]^(c>>8);
        c64=c;
        break;
      }
      case HASH_XXH64: xxh.update(p, n); break;
      default: break;
    }
  }

  // Big-endian digest into out (32 bytes max); returns its length.
  int final(uint8_t out[32]) {
    switch (algo) {
      case HASH_SHA1:   memcpy(out, sha1.result(), 20);   return 20;
      case HASH_SHA256: memcpy(out, sha256.result(), 32); return 32;
      case HASH_CRC32: case HASH_CRC32C:
        putBE32(out, c32^0xFFFFFFFFu); return 4;
      case HASH_CRC64:  putBE64(out, c64^~0ull); return 8;
      case HASH_XXH64:  putBE64(out, xxh.final()); return 8;
      default: return 0;
    }
  }
};

// Single-shot hash of a memory block (compress side).
inline int hashBlock(int algo, const uint8_t* p, int64_t n, uint8_t* out) {
  HashVerifier hv(algo);
  if (n>0) hv.update(p, (size_t)n);
  return hv.final(out);
}

#endif  // ZPQ_HASHALGOS_H