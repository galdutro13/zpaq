// Coupled modeled decoder for two exact PCOMP programs.
// Fall back to the original executable before an observable OUT or EOS.
#pragma once
#include <cstddef>
#include <cstring>
namespace libzpaq {
struct ModeledSink {
  enum Program { general, inverse, length };
  static constexpr U8 bwt[] = {
      239, 255, 39,  5,   96,  9,   255, 121, 0,   10, 68,  10,  207, 8,   132, 10,  207, 8,
      132, 10,  207, 8,   132, 80,  55,  1,   65,  55, 2,   65,  239, 0,   47,  10,  10,  68,
      1,   175, 255, 88,  27,  49,  63,  241, 28,  27, 119, 1,   4,   134, 112, 26,  24,  3,
      239, 255, 3,   24,  47,  245, 12,  66,  233, 47, 9,   92,  27,  49,  94,  26,  113, 9,
      63,  243, 74,  9,   23,  2,   66,  233, 47,  9,  92,  27,  49,  94,  26,  113, 9,   63,
      243, 12,  66,  233, 47,  9,   89,  70,  207, 8,  132, 112, 9,   63,  243, 31,  1,   12,
      67,  223, 0,   39,  8,   70,  215, 8,   88,  70, 57,  63,  243, 56,  0};
  static constexpr U8 lz[] = {
      239, 255, 47,  9,   12,  20,  28,  4,  55, 1,  55,  2,  56,  80,  67, 223, 0,  47,
      30,  66,  215, 6,   1,   88,  223, 1,  47, 8,  130, 55, 1,   4,   55, 2,   63, 11,
      25,  66,  175, 63,  135, 12,  55,  1,  4,  55, 2,   63, 57,  223, 1,  47,  16, 66,
      96,  9,   57,  7,   1,   2,   223, 0,  47, 1,  28,  55, 1,   63,  37, 239, 2,  47,
      10,  7,   2,   207, 8,   186, 55,  2,  26, 63, 23,  7,  2,   207, 8,  186, 80, 65,
      138, 2,   80,  31,  1,   69,  96,  17, 9,  57, 26,  67, 239, 0,   39, 245, 56, 0};
  static_assert(sizeof(bwt) == 123 && bwt[121] == 56);
  static_assert(sizeof(lz) == 108 && lz[106] == 56 && lz[41] == 12);
  static Program select(ZPAQL& z) {
    if (!z.rcode || z.rcode_size <= 0 || z.hbegin < 0 || z.hend <= z.hbegin ||
        size_t(z.hend) > z.header.size() || !z.m.size() || z.r.size() < 3)
      return general;
    const size_t n = z.hend - z.hbegin;
    const auto* bytes = &z.header[z.hbegin];
#ifndef ZPAQ_A64_NO_BWT_SINK
    if (n == sizeof bwt && !std::memcmp(bytes, bwt, n))
      return inverse;
#endif
#ifndef ZPAQ_A64_NO_LZ_SINK
    if (n == sizeof lz && !std::memcmp(bytes, lz, n))
      return length;
#endif
    return general;
  }
  static bool buffer(ZPAQL& z, int c) {
    if (unsigned(c) > 255u)
      return false;
    z.m(z.b++) = U8(c);
    z.a = c;
    z.f = 0;
    z.pc = z.hend - 1;
    return true;
  }
  static bool expand(ZPAQL& z, int c) {
    if (unsigned(c) > 255u)
      return false;
    // No effects before the complete transfer is known to fit.
    if ((z.d == 1 || z.d == 2) && (z.bufptr < 0 || z.bufptr >= z.outbuf.isize()))
      return false;
    if (z.d == 2 && (!z.r[1] || z.r[1] >= unsigned(z.outbuf.isize() - z.bufptr)))
      return false;
    if (z.d == 1 && z.bufptr + 1 >= z.outbuf.isize())
      return false;
    z.c = U32(c);
    z.pc = z.hend - 1;
    if (!z.d) {
      z.f = c < 64;
      z.d = z.f ? 1 : 2 + (c >> 6);
      z.r[1] = z.f ? c + 1 : 12 + (c & 63);
      z.a = z.r[2] = 0;
    } else if (z.d == 1) {
      z.a = --z.r[1];
      z.f = !z.a;
      if (z.f)
        z.d = 0;
      z.m(z.b++) = U8(c);
      z.outbuf[z.bufptr++] = char(c);
    } else if (z.d > 2) {
      z.r[2] = z.a = (z.r[2] << 8) | z.c;
      z.f = 1;
      --z.d;
    } else {
      z.c = z.b - ((z.r[2] << 8) | z.c) - 1;
      U32 left = z.r[1];
      // A word is legal only when a forward copy cannot consume
      // its own writes and both subranges fit before the next wrap.
      const U32 mask = U32(z.m.size() - 1);
      while (left >= 8) {
        const U32 src = z.c & mask, dst = z.b & mask;
        if (mask - src < 7 || mask - dst < 7 || (src - dst + 7u) < 15u)
          break;
        std::uint64_t word;
        std::memcpy(&word, &z.m[src], 8);
        std::memcpy(&z.m[dst], &word, 8);
        std::memcpy(&z.outbuf[z.bufptr], &word, 8);
        z.c += 8;
        z.b += 8;
        z.bufptr += 8;
        left -= 8;
      }
      while (left--) {
        const U8 x = z.m(z.c++);
        z.m(z.b++) = x;
        z.outbuf[z.bufptr++] = char(x);
      }
      z.a = z.d = z.f = 0;
    }
    return true;
  }
};
} // namespace libzpaq
