// ZPAQ 7.15. Public domain. See COPYING.
#pragma once

#include <array>
#include <bit>
#include <cstring>
#include <cstdint>
#include <span>

namespace libzpaq::indexed {
static_assert(std::endian::native == std::endian::little);
using Byte = unsigned char;
using Bytes = std::span<const Byte>;
constexpr size_t slice = 1u << 14;  // decompress() request and VM output buffer
constexpr size_t limit = 1u << 24;  // last lazy2 window without extra offset bits

// Gamma prefixes alternate a continuation flag and a data bit, LSB first.
// Limit the prefix to 13 pairs (the encoder caps matches at 49152 and
// literal runs at 4096). A longer prefix always returns zero.
constexpr unsigned gamma(uint64_t& bits, size_t& pos) {
  unsigned pairs = std::countr_zero(~unsigned(bits) & 0x55555555u) / 2;
  if (pairs > 13) return 0;
  pos += pairs * 2 + 1;
  unsigned n = 1;
  for (; pairs; --pairs) {
    n = n * 2 + ((bits >> 1) & 1);
    bits >>= 2;
  }
  bits >>= 1;
  return n;
}

struct Token {
  unsigned char width, count, offset, step;
};
// The first twelve bits describe the common short runs. The table
// supplies both the header width and the total step in bits. Longer
// headers and steps that do not fit in a byte take the general path.
constexpr Token prefix(unsigned low) {
  const unsigned tag = low & 3;
  size_t width = tag ? 5 : 2;
  uint64_t bits = low >> width;
  const unsigned value = gamma(bits, width);
  const unsigned count = tag ? value * 4 + (bits & 3) : value;
  if (tag) width += 2;
  const unsigned offset = tag ? (tag - 1) * 8 + ((low >> 2) & 7) : 0;
  const unsigned step = width + (tag ? offset : count * 8);
  if (width > 12 || step > 255) return {};
  return {Byte(width), Byte(count), Byte(offset), Byte(step)};
}
inline constexpr auto tokens = [] {
  std::array<Token, 4096> table{};
  for (unsigned i = 0; i < table.size(); ++i) table[i] = prefix(i);
  return table;
}();

// The dictionary is the output itself. Only accept references to bytes
// already decoded, without window wrap. Overlapping matches repeat forward.
inline void repeat(Byte* dst, size_t distance, size_t n) {
  if (distance >= n) {
    std::memcpy(dst, dst - distance, n);
    return;
  }
  if (distance == 1) {
    std::memset(dst, dst[-1], n);
    return;
  }
  while (n > distance) {
    std::memcpy(dst, dst - distance, distance);
    dst += distance;
    n -= distance;
    distance *= 2;
  }
  std::memcpy(dst, dst - distance, n);
}

// The source is a private flat copy with eight zero lookahead bytes.
// Check every logical consumption against the unpadded bit count. A false
// return discards all speculative output and leaves the real decoder intact.
inline size_t expand(Bytes padded, std::span<Byte> out, size_t minimum) {
  if (padded.size() < 9 || padded.size() > limit + 8 || out.size() > limit ||
      !minimum || minimum > out.size()) return 0;
  const size_t end = (padded.size() - 8) * 8;
  const size_t last = end / (slice * 8) * (slice * 8);
  const size_t cut = (minimum + slice - 1) / slice * slice;
  if (out.size() >= cut + slice) return 0;
  size_t pos = 0, done = 0, visible = out.size();
  while (done < out.size() && pos < end) {
    uint64_t bits;
    std::memcpy(&bits, padded.data() + pos / 8, 8);
    bits >>= pos % 8;
    const unsigned tag = bits & 3;
    auto token = tokens[bits & 4095];
    unsigned count = token.count;
    if (token.step) {
      // The next load depends only on the table lookup.
      pos += token.step;
      bits >>= token.width;
    } else {
      if (tag) token.offset = (tag - 1) * 8 + ((bits >> 2) & 7);
      bits >>= (tag ? 5 : 2);
      pos += (tag ? 5 : 2);
      count = gamma(bits, pos);
      if (!count) return 0;
      if (tag) {
        count = count * 4 + (bits & 3);
        pos += 2;
        bits >>= 2;
      }
      if (count > (tag ? 49152u : 4096u)) return 0;
      pos += tag ? token.offset : count * 8;
    }
    if (pos > end || count > out.size() - done) return 0;
    if (tag) {
      const unsigned k = token.offset;
      const unsigned high = 1u << k;
      const size_t distance = high + (bits & (high - 1));
      if (distance > done) return 0;
      // A full small store may touch only uncommitted space. Never
      // read ahead into the copy being written, even for short matches.
      auto* dst = out.data() + done;
      if (count <= 64 && distance >= 16 && out.size() - done >= count + 15) {
        for (unsigned i = 0; i < count; i += 16)
          std::memcpy(dst + i, dst + i - distance, 16);
      } else
        repeat(dst, distance, count);
    } else {
      if (count <= 5 && out.size() - done >= 8) {
        // The original load has at least 57 usable bits. Five literal
        // bytes and their complete length code use at most 47.
        std::memcpy(out.data() + done, &bits, 8);
      } else {
        const Byte* in = padded.data() + pos / 8 - count;
        const unsigned shift = pos % 8;
        size_t i = 0;
        for (; i + 7 <= count; i += 7) {
          uint64_t word;
          std::memcpy(&word, in + i, 8);
          word >>= shift;
          std::memcpy(out.data() + done + i, &word, 7);
        }
        for (; i < count; ++i)
          out[done + i] = Byte((in[i] | unsigned(in[i + 1]) << 8) >> shift);
      }
    }
    // The normal indexed reader stops after the first full 16 KiB
    // request that flushed the last required fragment. Preserve its
    // progress counter even if this hides part of the block's size table.
    if (done < cut && done + count >= cut &&
        pos - (tag ? 0 : (done + count - cut) * 8) <= last)
      visible = cut;
    done += count;
  }
  if (done != out.size() || end - pos >= 8 || padded[pos / 8] >> (pos % 8)) return 0;
  return visible;
}
}  // namespace libzpaq::indexed
