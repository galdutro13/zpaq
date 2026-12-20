// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <arm_neon.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>

namespace libzpaq::a64::lz {
static_assert(std::endian::native == std::endian::little);

// Tiny level-1 index segments touch at most one row per input byte.
// Remap the original 20-bit keys into dense rows, retaining the low
// three bits (XOR lookup order). No two logical rows share a slot.
struct ShortIndex {
  static constexpr unsigned limit = 1024;
  static bool eligible(size_t n, const int* args) {
    return n && n <= limit && args[0] == 0 && args[1] == 1 && args[2] == 5 &&
           args[3] == 0 && args[4] == 3 && args[5] == 20 && args[6] == 0;
  }
  // The first 8*n words are the zero-filled physical rows. The last
  // n words contain the next address for each real index insertion.
  static void prepare(const unsigned char* data, unsigned n, unsigned* next) {
    assert(n && n <= limit);
    unsigned rows[2 * limit]{};
    unsigned key = 0;
    rows[0] = 1;  // key 0 at position 0 maps to row 0
    for (unsigned i = 0; i + 9 < n; ++i) {
      key = ((key * 80) + (data[i + 5] + 1) * 123456791u) & ((1u << 20) - 1);
      const unsigned group = key >> 3;
      unsigned slot = ((group * 2654435761u) >> 21);
      // The map is at most half full. Store the full logical group
      // alongside the one-based first position at which it occurs.
      while (rows[slot] && rows[slot] >> 11 != group)
        slot = (slot + 1) & (2 * limit - 1);
      if (!rows[slot]) rows[slot] = (group << 11) | (i + 2);
      next[i] = ((rows[slot] & 2047) - 1) * 8 + (key & 7);
    }
  }
};

// p precedes i. The two ranges may overlap. Checking the remaining
// suffix at i also bounds every access to the earlier suffix at p.
inline unsigned match(const unsigned char* data, unsigned p, unsigned i, unsigned n,
                      unsigned maximum, unsigned length) {
  assert(p < i && i < n);
  const unsigned limit = std::min(maximum, n - i);
  while (length < limit && limit - length >= 8) {
    std::uint64_t old, current;
    std::memcpy(&old, data + p + length, 8);
    std::memcpy(&current, data + i + length, 8);
    if (const auto diff = old ^ current) return length + std::countr_zero(diff) / 8;
    length += 8;
  }
  while (length < limit && data[p + length] == data[i + length]) ++length;
  return length;
}

// Bits correspond to the scalar order row[(key & 7) ^ k]. Iterating
// from the least significant set bit preserves ties and the early exit.
inline unsigned candidates(const unsigned* row, unsigned key, unsigned tag, unsigned mask) {
  alignas(16) static constexpr auto bits = []() {
    std::array<std::array<unsigned, 8>, 8> rows{};
    for (unsigned a = 0; a < 8; ++a)
      for (unsigned j = 0; j < 8; ++j) rows[a][j] = 1u << (j ^ a);
    return rows;
  }();
  const auto* weights = bits[key & 7].data();
  const auto filter = vdupq_n_u32(mask);
  const auto seek = vdupq_n_u32(tag);
  const auto lo = vceqq_u32(vandq_u32(vld1q_u32(row), filter), seek);
  const auto hi = vceqq_u32(vandq_u32(vld1q_u32(row + 4), filter), seek);
  return vaddvq_u32(
      vorrq_u32(vandq_u32(lo, vld1q_u32(weights)), vandq_u32(hi, vld1q_u32(weights + 4))));
}

// In a literal run we only need to know whether a detailed search
// is necessary. A matching zero slot is a conservative false positive.
inline bool noCandidate(const unsigned* row, unsigned tag, unsigned mask) {
  const auto filter = vdupq_n_u32(mask);
  const auto seek = vdupq_n_u32(tag);
  const auto lo = vceqq_u32(vandq_u32(vld1q_u32(row), filter), seek);
  const auto hi = vceqq_u32(vandq_u32(vld1q_u32(row + 4), filter), seek);
  return vmaxvq_u32(vorrq_u32(lo, hi)) == 0;
}

// The first five bits of a match encode its distance class. Precompute
// only the length-dependent bits of the interleaved gamma code for short
// matches. Longer matches still use the full variable-length writer.
struct PackedLength {
  unsigned code, width;
};
inline constexpr auto lengths = [] {
  std::array<PackedLength, 256> table{};
  for (unsigned len = 4; len < table.size(); ++len) {
    unsigned code = 0, width = 5;
    for (int bit = std::bit_width(len) - 2; bit >= 2; --bit) {
      code |= (1u + 2 * ((len >> bit) & 1)) << width;
      width += 2;
    }
    ++width;
    code |= (len & 3) << width;
    table[len] = {code, width + 2};
  }
  return table;
}();

}  // namespace libzpaq::a64::lz
