// Bounded forward copy in the ZPAQL power-of-two M ring.
#pragma once
#include "libzpaq.h"
#include <algorithm>
#include <cstring>
namespace libzpaq::a64 {
inline void repeatRing(Array<U8>& m, char* out, size_t n, U32 b, U32 c) {
  const size_t mask = m.size() - 1;
  while (n) {
    const size_t src = c & mask, dst = b & mask;
    const size_t span = std::min({n, m.size() - src, m.size() - dst});
    auto* to = &m[dst];
    auto* from = &m[src];
    if (dst > src && dst - src < span) {
      // Forward overlap reads bytes produced by this very copy. Extend
      // whole periods from the initialized prefix and a final partial one.
      size_t ready = dst - src;
      std::memcpy(to, from, ready);
      while (ready < span) {
        const auto count = std::min(ready, span - ready);
        std::memcpy(to + ready, to, count);
        ready += count;
      }
    } else if (src != dst)
      std::memmove(to, from, span);
    std::memcpy(out, to, span);
    out += span;
    b += U32(span);
    c += U32(span);
    n -= span;
  }
}
} // namespace libzpaq::a64
