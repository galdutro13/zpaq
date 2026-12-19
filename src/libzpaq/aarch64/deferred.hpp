// Transfer a run of literals only during adaptive PCOMP warm-up.
// A normal invocation handles the byte that would flush the buffer.
#pragma once
#include "lazy.hpp"
#include "policy.hpp"
#include <bit>
#include <cstring>
namespace libzpaq {
struct DeferredLiterals {
  static_assert(std::endian::native == std::endian::little);
  static int take(ZPAQL& z, const U8* src, int left) {
    // No access to the compressed span is authorized by an output hint.
    if (left < 8 || z.rcode_size >= -1 || z.rcode || z.r.size() < 5 || z.r[1] != 4 ||
        z.r[2] < 8 || z.d > 7 || z.c >> z.d || !z.m.size() || z.bufptr < 0 ||
        z.bufptr >= z.outbuf.isize() || z.hbegin < 0 || z.hend <= z.hbegin ||
        z.hend > z.header.isize() ||
        !a64::LazyCompiler::matches({&z.header[z.hbegin], size_t(z.hend - z.hbegin)}))
      return 0;
    const auto at = z.r[4] & (z.m.size() - 1);
    const size_t n =
        std::min<size_t>({size_t(left), z.r[2], z.m.size() - at,
                          size_t(z.outbuf.isize() - z.bufptr - 1), size_t(-1 - z.rcode_size)});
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
    if (z.rcode_size != a64::policy::stay) {
      z.rcode_size += int(n);
      if (z.rcode_size == -1)
        z.rcode_size = 0;
    }
    return int(n);
  }
};
} // namespace libzpaq
