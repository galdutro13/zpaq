// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace libzpaq::a64 {
// Only the complete single stored block, single segment and no PCOMP.
// General archives, streaming clients and any uncertainty go to Decoder.
struct StoredBlock {
  using Byte = unsigned char;
  // Locator, signature, level, VM type, minimal all-zero stored header,
  // first segment marker. Every byte is required for the direct transfer.
  static constexpr Byte prefix[] = {0x37, 0x6b, 0x53, 0x74, 0xa0, 0x31, 0x83, 0xd3, 0x8c, 0xb2,
                                    0x28, 0xb0, 0xd3, 'z',  'P',  'Q',  2,    1,    7,    0,
                                    0,    0,    0,    0,    0,    0,    0,    1};
  static std::uint32_t length(const Byte* p) {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 |
           p[3];
  }
  const Byte* frames = nullptr;
  size_t bytes = 0;
  bool parse(const Byte* p, size_t n) {
    frames = nullptr;
    bytes = 0;
    if (!p || n < 16384 || n > 0x7fffffff || std::memcmp(p, prefix, sizeof(prefix)))
      return false;
    size_t i = sizeof(prefix);
    for (int j = 0; j < 2; ++j) {
      const void* zero = std::memchr(p + i, 0, n - i);
      if (!zero)
        return false;
      i = static_cast<const Byte*>(zero) - p + 1;
    }
    if (n - i < 6 || p[i++] != 0)
      return false;
    const auto* begin = p + i;
    if (p[i + 4] != 0)
      return false; // postprocessor type
    size_t total = 0;
    for (;;) {
      if (n - i < 4)
        return false;
      size_t count = length(p + i);
      i += 4;
      if (!count)
        break;
      if (count > n - i)
        return false;
      i += count;
      total += count;
    }
    if (!total || n - i < 2 || p[n - 1] != 255)
      return false;
    // decompress(Reader*,Writer*) calls readSegmentEnd() with no
    // destination. It consumes both checksum forms without verifying.
    if (!((n - i == 22 && p[i] == 253) || (n - i == 2 && p[i] == 254)))
      return false;
    frames = begin;
    bytes = total - 1;
    return true;
  }
  // Calls are restricted to disjoint StringBuffers after preflight.
  void copy(Byte* dest) const {
    const Byte* p = frames;
    size_t skip = 1;
    while (const auto n = length(p)) {
      std::memcpy(dest, p + 4 + skip, n - skip);
      dest += n - skip;
      skip = 0;
      p += 4 + n;
    }
  }
};
} // namespace libzpaq::a64
