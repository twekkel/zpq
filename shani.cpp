// shani.cpp - zpq-local (branch hash): SHA-NI acceleration glue.
//
// Compiles the vendored public-domain Jeffrey Walton SHA-1/SHA-256
// compression functions (lib/sha1-x86.c, lib/sha256-x86.c) for
// SHA+SSE4.1 via #pragma GCC target, so any -march baseline works
// (including the NOAVX2 x86-64-v2 build) and LTO preserves the
// per-function target. The functions run only after a runtime cpuid
// check (zpqHaveSHANI), so CPUs without SHA extensions never execute
// them; libzpaq falls back to its software SHA-1/SHA-256 code, which
// produces identical digests.
//
// License: this glue is public domain (same as zpq.cpp).
// The included Walton files are public domain (see their headers).

#include <stdint.h>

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

#else  // non-x86 or non-GNU compiler: no SHA-NI; stubs keep linking working

bool zpqHaveSHANI() { return false; }
void sha1_process_x86(uint32_t*, const uint8_t*, uint32_t) {}
void sha256_process_x86(uint32_t*, const uint8_t*, uint32_t) {}

#endif