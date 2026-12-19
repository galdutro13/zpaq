// All four prospective cut positions, repeated contexts, transitions across
// independent spans and the size where threshold-based cuts are disabled.
#include "archive/fragment_scan.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>
namespace fs = zpaq::fragment_scan;
struct State {
  unsigned h = 0, hits = 0;
  int last = 0;
  fs::Table o1{};
  size_t scalar(std::span<const fs::Byte> bytes, size_t size, unsigned minimum,
                unsigned threshold) {
    size_t i = 0;
    while (i < bytes.size()) {
      const unsigned c = bytes[i++];
      const bool hit = c == o1[last];
      hits += hit;
      h = (h + c + 1) * (hit ? 314159265u : 271828182u);
      o1[last] = c;
      last = c;
      if (h < threshold && size + i >= minimum) break;
    }
    return i;
  }
};
static size_t checks = 0, cuts = 0;
static size_t step(State& a, State& b, std::span<const fs::Byte> data, size_t past,
                   unsigned minimum, unsigned threshold) {
  ++checks;
  auto n = a.scalar(data, past, minimum, threshold);
  auto k = fs::scan(data, past, minimum, threshold, b.h, b.last, b.hits, b.o1);
  if (n != k || a.h != b.h || a.hits != b.hits || a.last != b.last || std::memcmp(a.o1, b.o1, 256))
    throw std::runtime_error("scan state");
  cuts += n < data.size();
  return n;
}
int main() try {
  constexpr auto maximum = std::numeric_limits<unsigned>::max();
  unsigned groups = 0;
  for (unsigned mask = 0; mask < 16; ++mask)
    for (unsigned cut = 1; cut <= 5; ++cut) {
      State a;
      fs::Byte input[] = {1, 2, 3, 4, 5, 6, 7, 8};
      for (unsigned j = 0; j < 4; ++j) a.o1[j] = ((mask >> j) & 1) ? j + 1 : 0;
      State b = a;
      if (step(a, b, input, 0, cut, maximum) != cut) throw std::runtime_error("wrong cut lane");
      ++groups;
    }
  for (unsigned pattern = 0; pattern < 256; ++pattern)
    for (unsigned cut = 1; cut <= 4; ++cut) {
      fs::Byte input[4];
      for (unsigned i = 0; i < 4; ++i) input[i] = (pattern >> (2 * i)) & 3;
      State a, b;
      step(a, b, input, 0, cut, maximum);
    }
  std::mt19937 gen(4767);
  std::vector<fs::Byte> input(4098);
  for (unsigned t = 0; t < 30000; ++t) {
    State a;
    for (auto& v : a.o1) v = fs::Byte(gen());
    a.h = gen();
    a.last = gen() & 255;
    a.hits = gen() & 65535;
    State b = a;
    const unsigned mask = 255u >> (gen() & 7);
    const size_t n = t < 4097 ? t : gen() % input.size();
    for (size_t j = 0; j < n; ++j) input[j] = fs::Byte(gen() & mask);
    const unsigned minimum = gen() % (n + 1);
    const unsigned threshold = t % 8 == 0 ? 0 : 1u << (gen() & 31);
    size_t used = 0;
    do {
      auto length = std::min(n - used, size_t(1 + (gen() & 511)));
      auto take = step(a, b, std::span(input).subspan(used, length), used, minimum, threshold);
      used += take;
      if (take < length || (a.h < threshold && used >= minimum)) break;
    } while (used < n);
  }
  std::printf("scan groups=%u contexts=256 spans=%zu early cuts=%zu checked\n", groups, checks,
              cuts);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "span=%zu %s\n", checks, e.what());
  return 1;
}
