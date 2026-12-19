// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include "../arm_features.h"
#include "stored.hpp"

#if defined(ZPAQ_APPLE_ARM_CRYPTO) && __clang_major__ >= 21 &&                                 \
    !defined(ZPAQ_A64_NO_STREAMING) && __has_include(<arm_sme.h>)
#include <arm_sme.h>
#define ZPAQ_A64_STREAMING_COPY
#endif

namespace libzpaq::a64 {
// The one-time cost of changing modes can exceed the savings on small buffers.
inline constexpr size_t streamingThreshold = 384 * 1024;

#ifdef ZPAQ_A64_STREAMING_COPY
inline bool streamingAvailable() {
  static const bool enabled = zpaq_detail::armFeature("hw.optional.arm.FEAT_SME2");
  return enabled;
}

// One streaming region per validated StoredBlock. Its frames have a big-endian
// length and the first nonempty frame starts with the no-PCOMP marker. No
// pointers escape and preflight guarantees the buffers are disjoint.
__arm_locally_streaming __attribute__((target("sme2"), noinline)) inline void
copyStreaming(const std::uint8_t* __restrict p, std::uint8_t* __restrict dst) {
  const size_t stride = 4 * svcntb();
  const auto all = svptrue_c8();
  size_t skip = 1;
  for (;;) {
    const size_t size =
        (size_t(p[0]) << 24) | (size_t(p[1]) << 16) | (size_t(p[2]) << 8) | p[3];
    if (!size)
      return;
    const auto* src = p + 4 + skip;
    size_t left = size - skip;
    p += size + 4;
    skip = 0;
    while (left >= stride) {
      svst1_u8_x4(all, dst, svld1_u8_x4(all, src));
      dst += stride;
      src += stride;
      left -= stride;
    }
    if (left) {
      const auto pred = svwhilelt_c8_u64(0, left, 4);
      svst1_u8_x4(pred, dst, svld1_u8_x4(pred, src));
      dst += left;
    }
  }
}
#else
inline bool streamingAvailable() {
  return false;
}
#endif

inline bool transfer(const StoredBlock& block, unsigned char* dst) {
#ifdef ZPAQ_A64_STREAMING_COPY
  if (block.bytes >= streamingThreshold && streamingAvailable()) {
    copyStreaming(block.frames, dst);
    return true;
  }
#endif
  block.copy(dst);
  return false;
}
} // namespace libzpaq::a64
