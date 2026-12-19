// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

namespace libzpaq::a64::lz {

// For lookahead one, even a distance of one byte and no leading
// literal can score at most floor((8*length-12)*5/8) when positive.
// A nonpositive candidate cannot displace the initial score of zero.
// Length is capped at 49152, so these expressions fit in 32 bits.
inline constexpr int lookaheadScore(unsigned length) {
  return 5 * int(length) - 8;
}
inline constexpr unsigned lastTie(int score) {
  return unsigned(score + 8) / 5;
}

// Keep the original search window even when the entire inverse fits.
// A lookahead crossing a window boundary is skipped by the partial ISA.
class RankMap {
  std::unique_ptr<unsigned[]> heap;
  unsigned* ranks = nullptr;
  unsigned* live = nullptr;
  unsigned next = 0, previous = 0;

  // For h=0 the current suffix is never visited. Including it lets
  // h=1 see the match at position i-1. Position zero is filtered below.
  void activate(unsigned i) {
    for (; next <= i; ++next) {
      const unsigned slot = ranks[next];
      live[slot / 32] |= 1u << (slot % 32);
    }
  }

 public:
  // Only a successful internal sort supplies a permutation. Heap use
  // is optional and capped at 16 MiB for each active block.
  void init(const unsigned* sa, unsigned n, unsigned* isa, unsigned capacity) {
    if (!n || n > (4u << 20)) return;
    assert(capacity >= 131072);
    // Every bitmap word is read in full, including the final one.
    const unsigned bitmap = 2 * ((n + 63) / 64);
    assert(bitmap <= capacity);
    if (n + bitmap <= capacity) {
      ranks = isa;
      live = isa + n;
    } else {
      heap.reset(new (std::nothrow) unsigned[n]);
      if (!heap) return;
      ranks = heap.get();
      live = isa;
    }
    // The partial inverse array in ht is zero-filled by Array.
    for (unsigned slot = 0; slot < n; ++slot) ranks[sa[slot]] = slot;
  }
  explicit operator bool() const { return ranks != nullptr; }

  template <class Visit>
  void search(const unsigned* sa, unsigned n, unsigned i, unsigned mask, unsigned bucket,
              unsigned lookahead, unsigned minMatch, const unsigned& blen, const int& score,
              Visit visit) {
    assert(ranks && i < n && lookahead <= 1);
    // A long match skips many source positions. For the next query
    // it is cheaper to inspect the bounded neighborhood directly.
    // Catch the bitmap up as soon as queries become dense again.
    const bool sparse = i >= previous + 512;
    previous = i;
#ifndef ZPAQ_A64_NO_RANK_PREFETCH
    // The inverse is complete, even when the live bitmap lags.
    // Only hint valid slots. A literal or match still consumes exactly
    // the same ranks in the same order as without these hints.
    constexpr unsigned ahead = 16;
    if (!sparse && n > 524288 && n - i > ahead) {
      const unsigned lead = ranks[i + ahead];
      __builtin_prefetch(sa + lead, 0, 3);
      __builtin_prefetch(live + lead / 32, 1, 3);
    }
#endif
    if (!sparse) activate(i);
    for (unsigned h = 0; h <= lookahead; ++h) {
      if (n - i <= h || ((i + h) ^ i) > mask) continue;
      const unsigned q = ranks[i + h];
      assert(q < n);
      for (int dir = -1; dir <= 1; dir += 2) {
        const unsigned end = std::min(bucket, dir < 0 ? q : n - 1 - q);
        if (sparse) {
          for (unsigned k = 1; k <= end; ++k) {
            const unsigned p = sa[q + dir * k] - h;
            if (p < i && visit(p, h)) break;
          }
          continue;
        }
        // Reverse the backward scan. In either direction, consume the
        // closest earlier suffix first. Distance includes inactive slots.
        bool done = false;
        for (unsigned k = 1; k <= end && !done;) {
          const unsigned s = q + dir * k;
          const unsigned offset = (dir < 0 ? ~s : s) & 63;
          std::uint64_t bits;
          std::memcpy(&bits, live + 2 * (s / 64), sizeof(bits));
          bits = (dir < 0 ? __builtin_bitreverse64(bits) : bits) >> offset;
          while (bits) {
            const unsigned distance = k + std::countr_zero(bits);
            if (distance > end) break;
            const unsigned p = sa[q + dir * distance] - h;
            if (p < i && visit(p, h)) {
              done = true;
              break;
            }
            bits &= bits - 1;
          }
          k += 64 - offset;
        }
      }
      if (score <= 0 || blen < minMatch) break;
    }
  }
};
}  // namespace libzpaq::a64::lz
