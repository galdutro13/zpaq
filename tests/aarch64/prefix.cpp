// Reconstruct both neighborhoods directly from the original suffix array.
#include "libzpaq/aarch64/prefix.hpp"
#include "third_party/divsufsort/divsufsort.h"
#include <array>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <vector>
using namespace libzpaq;
using Chain = libzpaq::a64::lz::PrefixChains;
using Bytes = std::vector<unsigned char>;
static unsigned long long checked, omitted, visited, invoked, refused, second;
static std::mt19937 gen(183273);
static unsigned indexAt, sizeAt;
static void require(bool ok, const char* s) {
  if (!ok) throw std::runtime_error(s);
}
static void exercise(const Bytes& in, int expect = -1) {
  const unsigned n = unsigned(in.size());
  sizeAt = n;
  indexAt = 0;
  std::vector<unsigned> memory(2u + n + 131072);
  memory.front() = memory.back() = 0xcb0000ac;
  unsigned* index = memory.data() + 1;
  const bool built = Chain::prepare(in.data(), n, index);
  require(memory.front() == 0xcb0000ac && memory.back() == 0xcb0000ac, "guard");
  if (expect != -1) require(built == bool(expect), "prefix selection");
  if (!built) {
    require(std::all_of(index, index + n + 131072, [](unsigned x) { return x == 0; }),
            "fallback reset");
    ++refused;
    return;
  }
  ++invoked;
  std::vector<int> sa(n);
  std::vector<unsigned> rank(n);
  require(divsufsort(in.data(), sa.data(), int(n)) == 0, "reference order");
  for (unsigned k = 0; k < n; ++k) rank[sa[k]] = k;
  for (unsigned i = 0; i + 1 < n; ++i) {
    indexAt = i;
    const bool skip = !(index[i] & Chain::mark);
    omitted += skip;
    for (unsigned h = 0; h <= 1 && n - i > h + 1; ++h) {
      const unsigned target = i + h;
      const unsigned q = rank[target];
      // h=1 can also target a position skipped as an independent h=0 search.
      if (skip && !h) {
        for (int dir : {-1, 1}) {
          for (unsigned k = 1; k <= 127 && q + dir * k < n; ++k) {
            const unsigned p = sa[q + dir * k];
            if (in[p] != in[i] || p + 1 >= n || in[p + 1] != in[i + 1]) break;
            if (p >= i) continue;
            unsigned len = 2;
            while (i + len < n && in[p + len] == in[i + len]) ++len;
            require(int(8 * len) - 11 - int(std::bit_width(i - p)) <= 0, "unmarked score");
            ++visited;
          }
        }
        continue;
      }
      if (h && i % 13) continue;
      Chain::Order o;
      Chain::sort(in.data(), n, index, i, h, o);
      ++checked;
      second += h;
      require(o.size && o.rank < o.size && o.entries[o.rank] == target, "center");
      for (int dir : {-1, 1}) {
        unsigned ord = 1;
        for (unsigned k = 1; k <= 127 && q + dir * k < n; ++k) {
          const unsigned p = sa[q + dir * k];
          if (in[p] != in[target] || p + 1 >= n || in[p + 1] != in[target + 1]) break;
          if (p < h || p >= target) continue;
          require(o.rank + dir * ord < o.size && o.entries[o.rank + dir * ord] == p, "order");
          ++visited;
          ++ord;
        }
        require(o.rank + dir * ord >= o.size, "extra candidate");
      }
    }
  }
}
int main() try {
  for (unsigned n : {0u,      1u,      17u,     4095u,   4096u,   8191u,   8192u,
                     8193u,   16387u,  65536u,  131071u, 131072u, 131073u, 262144u,
                     262145u, 475717u, 524287u, 524288u, 524289u, 1044481u}) {
    Bytes in(n);
    for (auto& x : in) x = gen();
    exercise(in, n >= 8192 && n <= 524288);
    if (n < 8192) continue;
    // Short distances around 16 and 4096, tail exhaustion and narrow ties.
    for (unsigned offset : {1u, 2u, 14u, 15u, 16u, 17u, 4094u, 4095u, 4096u, 4097u}) {
      const unsigned base = offset + 19;
      for (unsigned j = 0; j < 7; ++j) in[base + j] = in[base + j - offset];
    }
    for (unsigned j = 0; j < 16; ++j) in[n - 16 + j] = in[n - 49 + j];
    if (n > 131090)
      for (unsigned j = 0; j < 18; ++j) in[131069 + j] = in[12345 + j];
    exercise(in);
    std::fill(in.end() - 500, in.end(), 0xda);
    exercise(in, 0);
    std::fill(in.begin(), in.end(), 0);
    exercise(in, 0);
  }
  {
    // Two long identical spans amid high-entropy bytes must not make
    // the local sort compare a quadratic number of bytes.
    Bytes data(131072);
    for (auto& x : data) x = gen();
    exercise(data, 1);
    std::copy_n(data.begin() + 817, 1024, data.begin() + 90001);
    exercise(data, 0);
  }
  for (unsigned count : {16u, 63u, 64u, 126u, 127u, 128u, 129u, 255u}) {
    Bytes in(65537u);
    for (auto& x : in) x = gen();
    for (unsigned j = 0; j < count; ++j) {
      in[4100 + j * 12] = 21;
      in[4101 + j * 12] = 191;
      in[4102 + j * 12] = j % 7;
    }
    exercise(in, count >= 128 ? 0 : -1);
  }
  require(invoked >= 15 && refused > 20 && checked > 10000 && omitted > 500000 && second > 10000,
          "extent");
  std::printf(
      "prefix indexes=%llu declines=%llu orders=%llu second=%llu omitted=%llu candidates=%llu OK\n",
      invoked, refused, checked, second, omitted, visited);
} catch (const std::exception& ex) {
  std::fprintf(stderr, "n=%u i=%u %s\n", sizeAt, indexAt, ex.what());
  return 1;
}
