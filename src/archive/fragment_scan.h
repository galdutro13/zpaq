// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <arm_neon.h>
#include <bit>
#include <array>
#include <cstddef>
#include <span>

namespace zpaq::fragment_scan {
using Byte = unsigned char;
using Table = Byte[256];
constexpr unsigned multiple(bool hit) {
  return hit ? 314159265u : 271828182u;
}

// Four lanes hold the rolling hash after 1, 2, 3 and 4 bytes. For a fixed
// sequence of predictions, the coefficient of byte i in lane j is the
// product of multipliers i through j, modulo 2^32. Entries above j are 0.
// The old hash has the same coefficient as the first byte.
alignas(16) inline constexpr auto coefficients = [] {
  std::array<std::array<unsigned, 16>, 16> table{};
  for (unsigned bits = 0; bits < 16; ++bits) {
    for (unsigned i = 0; i < 4; ++i) {
      unsigned product = 1;
      for (unsigned j = i; j < 4; ++j) {
        product *= multiple((bits >> j) & 1);
        table[bits][4 * i + j] = product;
      }
    }
  }
  return table;
}();

// The caller caps the span at the fragment maximum. Stop at the first
// allowed cut and return the exact number of bytes consumed.
inline size_t scan(std::span<const Byte> data, size_t size, unsigned minimum, unsigned threshold,
                   unsigned& h, int& last, unsigned& hits, Table& o1) {
  // Keep the running hash in the last lane. Compute the byte terms
  // independently before consuming the previous four-byte prefix.
  auto state = vdupq_n_u32(h);
  size_t i = 0;
  while (data.size() - i >= 4) {
    const unsigned a = data[i], b = data[i + 1], c = data[i + 2], d = data[i + 3];
    const unsigned p = o1[last];
    o1[last] = a;
    const unsigned q = o1[a];
    o1[a] = b;
    const unsigned r = o1[b];
    o1[b] = c;
    const unsigned s = o1[c];
    o1[c] = d;
    const bool ha = p == a, hb = q == b, hc = r == c, hd = s == d;
    const unsigned bits = ha + 2 * hb + 4 * hc + 8 * hd;
    const auto* k = coefficients[bits].data();
    auto lanes = vmulq_n_u32(vld1q_u32(k + 4), b + 1);
    lanes = vmlaq_n_u32(lanes, vld1q_u32(k + 8), c + 1);
    lanes = vmlaq_n_u32(lanes, vld1q_u32(k + 12), d + 1);
    lanes = vmlaq_n_u32(lanes, vld1q_u32(k), a + 1);
    lanes = vmlaq_laneq_u32(lanes, vld1q_u32(k), state, 3);
    if (vminvq_u32(lanes) < threshold && size + i + 4 >= minimum) {
      // A possible cut can precede the minimum, and contexts can alias.
      // Undo the speculative stores in reverse before scalar replay.
      o1[c] = s;
      o1[b] = r;
      o1[a] = q;
      o1[last] = p;
      break;
    }
    state = lanes;
    last = d;
    hits += std::popcount(bits);
    i += 4;
  }
  h = vgetq_lane_u32(state, 3);
  while (i < data.size()) {
    const unsigned byte = data[i++];
    const bool predicted = o1[last] == byte;
    hits += predicted;
    h = (h + byte + 1) * multiple(predicted);
    o1[last] = byte;
    last = byte;
    if (h < threshold && size + i >= minimum) break;
  }
  return i;
}
}  // namespace zpaq::fragment_scan
