// Independent order and permutation checks for the internal suffix index.
// Supplying the same SA externally forces the bounded partial-index path.
// The sparse prefix index is checked separately against the actual SA.
#include "libzpaq/transforms.cpp"
#include "libzpaq/aarch64/ranks.hpp"
#include <array>
#include <algorithm>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace libzpaq;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
using Bytes = std::vector<unsigned char>;
using Order = std::vector<unsigned>;
static void require(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}
static void ordered(const Bytes& x, const unsigned* sa) {
  const unsigned n = unsigned(x.size());
  Order inverse(n + 1);
  for (unsigned j = 0; j < n; ++j) {
    require(sa[j] < n && !inverse[sa[j]], "permutation");
    inverse[sa[j]] = j + 1;
  }
  // A suffix is ordered by its leading byte and the position of the
  // following suffix. The empty suffix has rank zero.
  for (unsigned j = 1; j < n; ++j) {
    const auto a = sa[j - 1], b = sa[j];
    require(x[a] < x[b] || (x[a] == x[b] && inverse[a + 1] < inverse[b + 1]), "suffix order");
  }
}
static Bytes encode(const Bytes& x, int* args, const unsigned* external) {
  StringBuffer src;
  src.write(reinterpret_cast<const char*>(x.data()), int(x.size()));
  LZBuffer z(src, args, external);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_SUFFIX)
  if (!external && !z.chains) ordered(x, z.sa);
#else
  if (!external) ordered(x, z.sa);
#endif
  Bytes output;
  std::array<char, 32769> buf{};
  size_t step = 0;
  for (;;) {
    int got = z.read(buf.data(), external ? 32769 : 1 + int((++step * 76543) % 32769));
    if (!got) break;
    output.insert(output.end(), buf.data(), buf.data() + got);
    if (!external && (step & 3) == 1) {
      const auto c = z.get();
      if (c < 0) break;
      output.push_back(c);
    }
  }
  require(z.get() == -1, "suffix end");
  require(!src.size() || !std::memcmp(src.data(), x.data(), x.size()), "input mutation");
  return output;
}
static unsigned tests = 0;
static void check(const Bytes& x, int arg0, int mode, int ahead, int bucket) {
  Order sa(x.size() + 1);
  if (!x.empty())
    require(!divsufsort(x.data(), reinterpret_cast<int*>(sa.data()), int(x.size())), "sort");
  ordered(x, sa.data());
  const Order saved = sa;
  int args[9] = {arg0, mode, mode == 1 ? 4 : 12, 0, bucket, 21 + arg0, ahead};
  const auto external = encode(x, args, sa.data());
  require(sa == saved, "caller suffix array changed");
  const auto actual = encode(x, args, nullptr);
  require(external == actual, "internal/external encoding");
  ++tests;
}
// Arbitrary permutations exercise word ends, saturation and long jumps
// independently of the strings that happen to produce particular suffixes.
static void scanOrders() {
  std::mt19937 rng(423);
  unsigned calls = 0;
  for (unsigned n : {63u, 64u, 65u, 129u, 8195u, 131072u, 131073u, 262145u, 524287u, 524288u,
                     524289u, 1044481u}) {
    Order sa(n), inverse(n), scratch(131072);
    for (unsigned j = 0; j < n; ++j)
      sa[j] = j;
    std::shuffle(sa.begin(), sa.end(), rng);
    for (unsigned j = 0; j < n; ++j) inverse[sa[j]] = j;
    a64::lz::RankMap index;
    index.init(sa.data(), n, scratch.data(), 131072);
    require(bool(index), "test could not allocate rank map");
    for (unsigned i = 0, step = 0; i < n; ++step) {
      for (unsigned bucket : {127u, 0u, 1u, 7u, 31u, 63u, 64u, 255u}) {
        Order got, want;
        const unsigned until = (step & 1) ? (step % 11) : n;
        const auto visit = [&](Order& seen, unsigned p, unsigned h) {
          seen.push_back(p * 2 + h);
          return seen.size() == until;
        };
        const auto record = [&](unsigned p, unsigned h) { return visit(got, p, h); };
        index.search(sa.data(), n, i, 131071, bucket, 1, 4, 4, 1, record);
        for (unsigned h = 0; h <= 1; ++h) {
          if (n - i <= h || (i + h) / 131072 != i / 131072) continue;
          const unsigned q = inverse[i + h];
          for (int dir : {-1, 1}) {
            for (unsigned k = 1; k <= bucket; ++k) {
              const unsigned s = q + dir * k;
              if (s >= n) break;
              const unsigned p = sa[s] - h;
              if (p < i && visit(want, p, h)) break;
            }
          }
        }
        require(got == want, "ordered sparse scan");
        ++calls;
      }
      if (i + 1 == n) break;
      constexpr unsigned spans[] = {1,   1, 63,   64, 65,    1,     511, 512,
                                    513, 1, 4096, 1,  49152, 49152, 1};
      const unsigned stride = (n < 1024 || i % 131072 >= 131070) ? 1 : spans[step % 15];
      const unsigned boundary = (i / 131072 + 1) * 131072;
      // Include both sides of the prefetch cutoff and the last word.
      if (n - i <= 67)
        ++i;
      else
        i = std::min({n - 67, i + stride, i + 1 < boundary ? boundary - 1 : boundary});
    }
  }
  std::printf("rank scans with gaps and cutoffs=%u OK\n", calls);
}
static void checkScores() {
  std::uint64_t comparisons = 0, thresholds = 0, ties = 0;
  for (int h : {0, 1}) {
    int last = 0;
    for (int len = h; len <= 3 * (1 << 14); ++len) {
      const int bound = std::max(0, h ? a64::lz::lookaheadScore(len) : 8 * len - 12);
      int best = 0;
      for (int leading = 0; leading <= h; ++leading)
        for (int width = 1; width <= 22; ++width)
          for (int empty = 0; empty <= 1; ++empty) {
            int score = (len - leading) * 8 - width - 4 * (empty && leading) - 11;
            for (int i = 0; i < h; ++i)
              score = score * 5 / 8;
            best = std::max(best, score);
            require(score <= bound, "upper score bound");
            ++comparisons;
          }
      require(bound == best && best >= last, "monotone tight upper bound");
      last = best;
      if (bound)
        ++ties;
      for (int history = std::max(0, bound - 20); history <= bound + 20; ++history) {
        const int cutoff = h ? int(a64::lz::lastTie(history)) : (history + 12) / 8;
        require((bound <= history) == (len <= cutoff), "tie boundary");
        ++thresholds;
      }
    }
  }
  std::printf("%llu candidate scores, %llu threshold checks, %llu positive tie boundaries OK\n",
              (unsigned long long)comparisons, (unsigned long long)thresholds,
              (unsigned long long)ties);
}

int main(int argc, char**) try {
  checkScores();
  scanOrders();
  std::mt19937 rng(932);
  unsigned k = 0;
  for (unsigned n :
       {0u,      1u,      2u,      19u,     31u,     32u,     33u,      127u,    128u,
        129u,    8191u,   8192u,   8193u,   65535u,  65536u,  65537u,   131071u, 131072u,
        131073u, 131079u, 262144u, 262145u, 524288u, 524289u, 1044480u, 1044481u}) {
    Bytes data(n);
    for (auto& x : data) x = static_cast<unsigned char>(rng());
    for (unsigned i = 0; i + 88 < n; i += 137) {
      if (!(i % 3))
        std::fill_n(data.data() + i, 88, 0);
      else if (i >= 137)
        std::memcpy(data.data() + i, data.data() + i - 137, 88);
    }
    if (n > 24) std::fill(data.end() - 23, data.end(), 0);
    check(data, 0, 1, 1, 7);
    check(data, 0, 2, int(k % 3), k % 9);
    if (n > 131072 && n < 524290) {
      std::fill(data.begin(), data.end(), 0);
      check(data, 0, 1, 1, 7);
    }
    ++k;
  }
  // Dense, sparse and dense again. The raw rank and bitmap paths
  // see long gaps and transitions both next to and across a page.
  for (unsigned span : {63u, 64u, 65u, 511u, 512u, 513u, 49152u, 49153u}) {
    Bytes data(272111);
    for (auto& x : data) x = static_cast<unsigned char>(rng());
    for (unsigned i = 11; i < 4096; ++i) data[i] = data[i % 11];
    std::copy_n(data.begin() + 10000, span, data.begin() + 131068);
    check(data, 0, 1, 1, 7);
    check(data, 0, 2, 1, 7);
  }
  if (argc > 1)
    for (unsigned n : {1048581u, 2097152u, 4194303u, 4194304u, 4194305u}) {
      Bytes data(n);
      for (auto& x : data) x = static_cast<unsigned char>(rng());
      const int arg0 = n <= 2097152 ? 1 : n <= 4194304 ? 2 : 3;
      check(data, arg0, 1, 1, 7);
      for (unsigned j = 0; j < n; ++j) data[j] = j % 31;
      check(data, arg0, 2, 1, 7);
    }
  std::printf("SA permutation, order, index boundaries, external array and partial reads=%u OK\n",
              tests);
} catch (const std::exception& e) {
  std::fprintf(stderr, "case %u: %s\n", tests, e.what());
  return 1;
}
