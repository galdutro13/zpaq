// ZPAQ 7.15. Public domain. See COPYING.
// Exact LZ77 search for sparse two-byte prefixes. All conditions are local
// to this search. The LZ method in the header is never changed.
#pragma once
#include <algorithm>
#include <cassert>
#include <bit>
#include <cstring>
#include <cstdint>

namespace libzpaq::a64::lz {
// At h=0 a common prefix shorter than two bytes scores at most zero.
// A second search (h=1) is only reached for length >=4 and score >=2:
// 4*8 - bit_width(distance) - 11 >= 2 for blocks up to 512 KiB.
// With fewer than two bytes in common beyond h=1, the new score is
// at most (2*8 - 1 - 11)*5/8 == 2. Ties cannot displace the winner.
//
// Thus a two-byte group contains every scoring candidate. The full group
// is contiguous in the suffix array. It includes at most 127 positions,
// within the 127-slot search distance even counting inactive suffixes.
// The first nonmember would stop scanning, as its length is below four.
struct PrefixChains {
  static constexpr unsigned mask = (1u << 20) - 1;
  static constexpr unsigned mark = 1u << 31;
  static constexpr unsigned width = 65536;
  static unsigned key(const unsigned char* p) {
    std::uint16_t value;
    std::memcpy(&value, p, 2);
    return value;
  }
  // Use the already zero-filled SA and partial inverse space for a
  // chain of earlier occurrences and two tables of 65536 entries. The
  // initial sample only avoids work. Hard limits are checked in full.
  static bool prepare(const unsigned char* data, unsigned n, unsigned* index) {
    if (n < 8192 || n > (1u << 19)) return false;
    unsigned counts[256]{};
    for (unsigned k = 0; k < 4096; ++k)
      if (++counts[data[k]] > 100) return false;
    unsigned probe[4096]{}, repeats = 0;
    for (unsigned i = 0; i + 4 <= std::min(n, 65536u); i += 4) {
      unsigned value;
      std::memcpy(&value, data + i, 4);
      auto& prior = probe[(value * 2654435761u) >> 20];
      if (value == prior && ++repeats >= 8) return false;
      prior = value;
    }
    auto* head = index + n;
    auto* history = head + width;
    unsigned candidates = 0, run = 0;
    const auto decline = [&]() {
      std::fill_n(index, n + 2 * width, 0u);
      return false;
    };
    for (unsigned i = 0; i < n - 1; ++i) {
      const unsigned k = key(data + i);
      // Upper bits count occurrences. Low bits carry a one-based link.
      const unsigned prev = head[k];
      const unsigned last = prev & mask;
      if (prev >= (127u << 20)) return decline();
      head[k] = (i + 1) + ((prev & ~mask) + (1u << 20));
      const unsigned delta = i + 1 - last;
      // A match with at most one byte never scores. A two-byte
      // match needs a distance < 16 for a strictly positive score.
      const unsigned third = i + 2 < n ? data[i + 2] : 0;
      // Two 5-bit projections of the third byte. A collision costs
      // a full query but a true match always sets both bits.
      const unsigned bit = 1u << (third & 31);
      const unsigned prior = history[k];
      const unsigned flag = 1u << (((third * 233u) >> 5) & 31);
      history[k] = prior | bit | flag;
      const unsigned possible = ((prior & (bit | flag)) == (bit | flag)) || delta < 16;
      index[i] = last | (possible << 31);
      candidates += possible;
      // A repeated substring of 66 bytes entails at least 64 successive
      // hits. Bound the cost of tie breaking even in a mostly sparse file.
      run = possible ? run + 1 : 0;
      if (run == 64) return decline();
    }
    index[n - 1] = 0;
    if (candidates >= n / 6) return decline();
    return true;
  }

  struct Order {
    unsigned entries[128];
    unsigned size = 0, rank = 0;
  };
  // Only earlier suffixes participate. For h=1, position zero
  // would underflow after subtracting h and is omitted too.
  static void sort(const unsigned char* data, unsigned n, const unsigned* index, unsigned i,
                   unsigned h, Order& out) {
    const unsigned q = i + h;
    assert(q < n);
    assert(h <= 1 && n - q >= 2);
    out.size = 1;
    out.entries[0] = q;
    for (unsigned prev = index[q] & mask; prev > h; prev = index[prev - 1] & mask) {
      assert(out.size < 128);
      out.entries[out.size++] = prev - 1;
    }
    std::sort(out.entries, out.entries + out.size, [&](unsigned a, unsigned b) {
      if (a == b) return false;
      const unsigned common = n - std::max(a, b);
      assert(common >= 2);
      if (common > 2 && data[a + 2] != data[b + 2]) return data[a + 2] < data[b + 2];
      if (common == 2) return a > b;
      const int order = std::memcmp(data + a + 2, data + b + 2, common - 2);
      return order ? order < 0 : a > b;
    });
    out.rank = 0;
    while (out.entries[out.rank] != q) ++out.rank;
  }
};
}  // namespace libzpaq::a64::lz
