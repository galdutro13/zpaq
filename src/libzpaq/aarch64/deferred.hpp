// Transfer a run of literals or one offset symbol during adaptive PCOMP warm-up.
// A normal invocation handles the byte that would flush the buffer.
#pragma once
#include "lazy.hpp"
#include "ring.hpp"
#include "policy.hpp"
#include <bit>
#include <cstring>
namespace libzpaq {
struct DeferredLiterals {
  static_assert(std::endian::native == std::endian::little);
  // In the lazy2 offset state one input byte either supplies more
  // bits or finishes the match. Never consume a symbol that could flush.
  static bool offset(ZPAQL& z, U8 byte) {
    if (z.rcode_size >= -1 || z.rcode || z.r.size() < 8 || z.r[1] != 2 || z.r[3] > 31 ||
        z.d > 31 || !z.m.size() || z.bufptr < 0 || z.bufptr >= z.outbuf.isize() ||
        z.hbegin < 0 || z.hend <= z.hbegin || z.hend > z.header.isize() ||
        !a64::LazyCompiler::matches({&z.header[z.hbegin], size_t(z.hend - z.hbegin)}))
      return false;
    const U32 bits = z.r[3], next = z.d + 8, carry = z.c + (U32(byte) << z.d);
    if (bits <= next) {
      const U32 len = z.r[2];
      if (len >= U32(z.outbuf.isize() - z.bufptr))
        return false;
      const U32 top = 1u << bits, dist = top + (carry & (top - 1));
      a64::repeatRing(z.m, &z.outbuf[z.bufptr], len, z.r[4], z.r[4] - dist);
      z.bufptr += int(len);
      z.r[6] = carry;
      z.r[7] = next;
      z.r[4] += len;
      z.c = carry >> bits;
      z.d = next - bits;
      z.b = bits;
      z.r[1] = 0;
    } else {
      z.c = carry;
      z.d = next;
    }
    z.a = z.r[1];
    z.f = 0;
    z.pc = z.hend - 1;
    if (z.rcode_size != a64::policy::stay && ++z.rcode_size == -1)
      z.rcode_size = 0;
    return true;
  }
  // A caller can ask for several short slices from the same stored
  // frame. For a cold lazy2 program, price up to four such requests
  // once. A continuation is not evidence of a new, independent stream.
  // Keep counting actual symbols toward publication during the delay.
  static size_t partialWork(ZPAQL& z, size_t remaining, U32 wanted, bool first) {
    const size_t request = wanted;
    const auto visible = std::min(remaining, request);
    if (request < 4096 || !visible || z.rcode || z.rcode_size >= -1 || z.hbegin < 0 ||
        z.hend <= z.hbegin || z.hend > z.header.isize() ||
        a64::activeCache.load(std::memory_order_acquire) ||
        !a64::LazyCompiler::matches({&z.header[z.hbegin], size_t(z.hend - z.hbegin)}))
      return visible;
    if (first)
      return std::min(remaining, request * 4);
    if (z.rcode_size < -1 - a64::postWarmup && remaining <= request * 4)
      return 0;
    return visible;
  }

  static void start(ZPAQL& z) {
    z.rcode_size = a64::policy::delay(2048);
  }

  // Inspect only a complete, buffered word at the start of a new
  // unmodeled stream. Two zero bits followed by N continuation bits
  // suggest at least 2^N literals in a valid stream. Any prefix only sets
  // the warm-up budget. Never use the estimate for a copy or a read.
  static bool opening(ZPAQL& z, const U8* src, size_t bytes) {
    if (bytes < 4 || !src || z.rcode || z.rcode_size != -1 - a64::postWarmup || z.hbegin < 0 ||
        z.hend <= z.hbegin || z.hend > z.header.isize() ||
        a64::activeCache.load(std::memory_order_acquire))
      return false;
    U32 prefix;
    std::memcpy(&prefix, src, 4);
    constexpr unsigned pairs = 12;
    constexpr U32 required = 0x55555554u & ((1u << (pairs * 2 + 1)) - 1u);
    return (prefix & (required | 3u)) == required &&
           a64::LazyCompiler::matches({&z.header[z.hbegin], size_t(z.hend - z.hbegin)});
  }

  static int take(ZPAQL& z, const U8* src, int left, bool discountLiterals = false) {
    // No access to the compressed span is authorized by an output hint.
    if (left < 8 || z.rcode_size >= -1 || z.rcode || z.r.size() < 5 || z.r[1] != 4 ||
        z.r[2] < 8 || z.d > 7 || z.c >> z.d || !z.m.size() || z.bufptr < 0 ||
        z.bufptr >= z.outbuf.isize() || z.hbegin < 0 || z.hend <= z.hbegin ||
        z.hend > z.header.isize() ||
        !a64::LazyCompiler::matches({&z.header[z.hbegin], size_t(z.hend - z.hbegin)}))
      return 0;
    const auto at = z.r[4] & (z.m.size() - 1);
    const size_t n = std::min<size_t>({size_t(left), z.r[2], z.m.size() - at,
                                       size_t(z.outbuf.isize() - z.bufptr - 1),
                                       size_t(discountLiterals ? left : -1 - z.rcode_size)});
    if (n < 8)
      return 0;
    auto* out = &z.outbuf[z.bufptr];
    auto* memory = &z.m[at];
    U32 carry = z.c;
    const unsigned shift = z.d;
    size_t i = 0;
    if (!shift) {
      std::memcpy(out, src, n);
      std::memcpy(memory, src, n);
      i = n;
    } else {
      for (; i + 8 <= n; i += 8) {
        U64 bits;
        std::memcpy(&bits, src + i, 8);
        const U64 data = (bits << shift) | carry;
        carry = U32(bits >> (64 - shift));
        std::memcpy(memory + i, &data, 8);
        std::memcpy(out + i, &data, 8);
      }
    }
    for (; i < n; ++i) {
      carry |= U32(src[i]) << shift;
      memory[i] = U8(carry);
      out[i] = char(carry);
      carry >>= 8;
    }
    z.c = carry;
    z.b = z.r[4] += U32(n);
    z.a = z.r[2] -= U32(n);
    if (!z.a)
      z.r[1] = 0;
    z.f = !z.a;
    z.bufptr += int(n);
    z.pc = z.hend - 1;
    if (!discountLiterals && z.rcode_size != a64::policy::stay) {
      z.rcode_size += int(n);
      if (z.rcode_size == -1)
        z.rcode_size = 0;
    }
    return int(n);
  }
};
} // namespace libzpaq
