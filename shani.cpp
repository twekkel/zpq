// shani.cpp - zpq-local (branch hash): hardware acceleration glue.
//
// 1. Compiles the vendored public-domain Jeffrey Walton SHA-1/SHA-256
//    compression functions (lib/sha1-x86.c, lib/sha256-x86.c) for
//    SHA+SSE4.1 via #pragma GCC target, so any -march baseline works
//    (including the NOAVX2 x86-64-v2 build) and LTO preserves the
//    per-function target. The functions run only after a runtime cpuid
//    check (zpqHaveSHANI), so CPUs without SHA extensions never execute
//    them; libzpaq falls back to its software SHA-1/SHA-256 code, which
//    produces identical digests.
// 2. Hardware CRC-32C via the SSE4.2 crc32 instruction (zpq_crc32c_hw),
//    runtime-dispatched via zpqHaveSSE42; the table fallback in
//    hashalgos.h computes the identical running state.
//
// License: this glue is public domain (same as zpq.cpp).
// The included Walton files are public domain (see their headers).

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))

#pragma GCC push_options
#pragma GCC target("sha,sse4.1")
#include "lib/sha1-x86.c"
#include "lib/sha256-x86.c"
#pragma GCC pop_options

#include <cpuid.h>

// True if the CPU supports Intel SHA extensions (CPUID.7.0:EBX bit 29).
bool zpqHaveSHANI() {
  static const bool have = [] {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid_max(0, 0) < 7) return false;
    __cpuid_count(7, 0, a, b, c, d);
    return (b & (1u << 29)) != 0;
  }();
  return have;
}

#pragma GCC push_options
#pragma GCC target("sse4.2")
#include <nmmintrin.h>

// Hardware CRC-32C (Castagnoli) via the SSE4.2 crc32 instruction.
// crc is the running state (caller inits to 0xFFFFFFFF and applies the
// final XOR); the instruction chain is equivalent to the table byte
// update, so the hw and table paths produce identical states and can be
// mixed across update() calls.
uint32_t zpq_crc32c_hw(uint32_t crc, const uint8_t* p, size_t n) {
#if defined(__x86_64__)
  while (n >= 8) {
    uint64_t v;
    memcpy(&v, p, 8);
    crc = _mm_crc32_u64(crc, v);
    p += 8; n -= 8;
  }
#else
  while (n >= 4) {
    uint32_t v;
    memcpy(&v, p, 4);
    crc = _mm_crc32_u32(crc, v);
    p += 4; n -= 4;
  }
#endif
  while (n--)
    crc = _mm_crc32_u8(crc, *p++);
  return crc;
}
#pragma GCC pop_options

// True if the CPU supports SSE4.2 (CPUID.1:ECX bit 20).
bool zpqHaveSSE42() {
  static const bool have = [] {
    unsigned a = 0, b = 0, c = 0, d = 0;
    __cpuid_count(1, 0, a, b, c, d);
    return (c & (1u << 20)) != 0;
  }();
  return have;
}

#else  // non-x86 or non-GNU compiler: no hardware paths; stubs keep linking working

bool zpqHaveSHANI() { return false; }
void sha1_process_x86(uint32_t*, const uint8_t*, uint32_t) {}
void sha256_process_x86(uint32_t*, const uint8_t*, uint32_t) {}
bool zpqHaveSSE42() { return false; }
uint32_t zpq_crc32c_hw(uint32_t crc, const uint8_t*, size_t) { return crc; }

#endif