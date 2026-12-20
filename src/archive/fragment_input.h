// ZPAQ 7.15. Public domain. See COPYING.
#pragma once

#include "archive/fragment_scan.h"
#include "libzpaq.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace zpaq::fragment_scan {
// A fragment lives in this window through lookup, hashing and append.
// Only the unfinished fragment at a window boundary needs to move.
class Input {
  libzpaq::Array<Byte> bytes;
  const unsigned maximum;
  size_t begin = 0, end = 0;

 public:
  explicit Input(unsigned maximum) : bytes(std::max(65536u, maximum)), maximum(maximum) {}
  void reset() { begin = end = 0; }
  std::span<const char> next(FILE* file, unsigned minimum, unsigned threshold,
                             unsigned& hits, Table& o1, bool& eof) {
    size_t pos = begin;
    unsigned hash = 0;
    int last = 0;
    auto* base = &bytes[0];
    for (;;) {
      if (pos == end) {
        if (end == bytes.size()) {
          pos -= begin;
          if (pos) std::memmove(base, base + begin, pos);
          begin = 0;
          end = pos;
        }
        const auto room = std::min<size_t>(bytes.size() - end, 256u << 10);
        const size_t count = std::fread(base + end, 1, room, file);
        if (!count) {
          eof = true;
          break;
        }
        end += count;
      }
      const size_t available = std::min(end - pos, maximum - (pos - begin));
      pos += scan({base + pos, available}, pos - begin, minimum, threshold, hash, last, hits, o1);
      if (pos - begin >= maximum || (hash < threshold && pos - begin >= minimum)) break;
    }
    const auto data = std::span(reinterpret_cast<const char*>(base + begin), pos - begin);
    begin = pos;
    return data;
  }
};
}  // namespace zpaq::fragment_scan
