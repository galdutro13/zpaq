// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <memory>
#include <new>

namespace libzpaq::indexed {
static_assert(std::endian::native == std::endian::little);
// Invert the exact small-window BWT PCOMP. The last column has an
// extra sentinel at primary, followed by the little-endian primary row.
// Build the stable last-to-first mapping instead of its inverse. A
// sequential store packs the byte and its 24-bit next row together.
inline bool inverse(std::span<const unsigned char> input, std::span<uint32_t> links,
                    std::span<unsigned char> dest) {
  const size_t n = dest.size();
  if (!n || n >= 1u << 24 || input.size() != n + 5 || links.size() <= n) return false;
  uint32_t primary;
  std::memcpy(&primary, &input[n + 1], 4);
  if (!primary || primary > n || input[primary] != 255) return false;
  uint32_t rank[256]{};
  for (size_t j = 0; j <= n; ++j) ++rank[input[j]];
  --rank[255];
  uint32_t start = 1;
  for (auto& count : rank) {
    const uint32_t freq = count;
    count = start;
    start += freq;
  }
  if (n >= (1u << 19)) {
    std::unique_ptr<uint32_t[]> pairs(new (std::nothrow) uint32_t[65536]());
    if (pairs) {
      // Each F[c] group is an interval in the sorted first column.
      // For second-step ranks count the L symbols inside each interval.
      for (unsigned c = 0; c < 256; ++c) {
        const unsigned end = c == 255 ? unsigned(n + 1) : rank[c + 1];
        for (unsigned p = rank[c]; p < end; ++p)
          if (p != primary) ++pairs[c * 256 + input[p]];
      }
      uint32_t start2[256];
      std::memcpy(start2, rank, sizeof(start2));
      ++start2[input[0]];
      for (unsigned i = 0; i < 65536; ++i) {
        const auto count = pairs[i];
        pairs[i] = start2[i & 255];
        start2[i & 255] += count;
      }
      for (unsigned j = 0; j <= n; ++j) {
        const auto c = input[j];
        if (j == primary) {
          links[j] = 0;
          continue;
        }
        const auto k = rank[c]++;
        const auto q = input[k];
        links[j] = k == primary ? 0 : pairs[c * 256 + q]++ << 8 | q;
      }
      uint32_t row = 0;
      for (size_t j = n; j > 1; j -= 2) {
        const uint32_t link = links[row];
        if (!link) return false;
        dest[j - 1] = input[row];
        dest[j - 2] = link;
        row = link >> 8;
      }
      if (!(n & 1)) return row == primary;
      dest[0] = input[row];
      return row != primary && links[row] == 0;
    }
  }
  const auto fill = [&](size_t j, size_t end) {
    for (; j < end; ++j) {
      const auto c = input[j];
      links[j] = c | rank[c]++ << 8;
    }
  };
  fill(0, primary);
  fill(primary + 1, n + 1);
  links[primary] = 0;
  // Every successor is in [1,n], apart from primary -> 0. Reject
  // shorter cycles even when their length divides n+1.
  uint32_t row = 0;
  for (size_t j = n; j; --j) {
    if (row == primary) return false;
    const uint32_t link = links[row];
    dest[j - 1] = link;
    row = link >> 8;
  }
  return row == primary;
}
}  // namespace libzpaq::indexed
