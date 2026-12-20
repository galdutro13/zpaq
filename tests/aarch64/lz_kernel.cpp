// Exhaustive permutations, matches ending at an unreadable page and
// independent decoding of short length codes. This target is arm64 only.
#include "libzpaq/aarch64/lz.hpp"
#include <sys/mman.h>
#include <unistd.h>
#include <cstdio>
#include <stdexcept>
#include <random>
#include <vector>

namespace lz = libzpaq::a64::lz;
static void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

static unsigned permutations() {
  unsigned count = 0;
  for (unsigned bits : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}) {
    const auto mask = (1u << bits) - 1;
    for (unsigned tag : {0u, 1u, mask & 255u}) {
      for (unsigned salt = 0; salt < 8; ++salt) {
        for (unsigned which = 0; which < 256; ++which) {
          unsigned row[8]{};
          for (unsigned k = 0; k < 8; ++k)
            row[salt ^ k] = (k << bits) | (tag ^ unsigned(!((which >> k) & 1)));
          const auto found = lz::candidates(row, salt + 304, tag, mask);
          require(which == found, "bucket contents or tie order");
          require(lz::noCandidate(row, tag, mask) == !which, "empty row");
          ++count;
        }
      }
    }
  }
  return count;
}

static unsigned boundaries() {
  size_t page = size_t(sysconf(_SC_PAGESIZE));
  require(page >= 4096 && page <= 65536, "system page size");
  auto* data = static_cast<unsigned char*>(
      mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
  require(data != MAP_FAILED, "mapping");
  require(!mprotect(data + page, page, PROT_NONE), "guard page");
  std::memset(data, 42, page);
  unsigned count = 0;
  for (unsigned length = 0; length <= 128; ++length) {
    // At least one readable byte in the current suffix, as in fillLz.
    const auto n = unsigned(page);
    const auto i = n - std::max(length, 1u);
    for (unsigned distance : {1u, 2u, 3u, 7u, 8u, 9u, 15u, 31u, 257u}) {
      const auto p = i - distance;
      for (unsigned changed = 0; changed <= length; ++changed) {
        if (changed < length) data[i + changed] ^= 1;
        for (unsigned start : {0, 1, 3, 9}) {
          unsigned expected = start;
          while (expected < length && data[p + expected] == data[i + expected]) ++expected;
          require(lz::match(data, p, i, n, length, start) == expected, "bounded match length");
          if (length)
            require(lz::match(data, p, i, n, 49152, start) == expected, "bounded suffix end");
          ++count;
        }
        if (changed < length) data[i + changed] ^= 1;
      }
    }
  }
  require(!munmap(data, 2 * page), "unmap");
  return count;
}

static unsigned decodeLengths() {
  unsigned count = 0;
  for (unsigned n = 4; n < 256; ++n) {
    const auto x = lz::lengths[n];
    unsigned value = 1;
    unsigned pos = 5;
    require((x.code & 31) == 0, "distance class not clear");
    while (pos < 31 && ((x.code >> pos++) & 1)) {
      value = value * 2 + ((x.code >> pos++) & 1);
    }
    require(x.width == pos + 2 && x.width <= 18, "code size");
    require(4 * value + (x.code >> pos) == n, "gamma length");
    ++count;
  }
  return count;
}

static unsigned smallRows() {
  using Index = lz::ShortIndex;
  int args[] = {0, 1, 5, 0, 3, 20, 0};
  require(!Index::eligible(0, args) && !Index::eligible(Index::limit + 1, args), "index limits");
  for (auto& a : args) {
    ++a;
    require(!Index::eligible(45, args), "nonstandard table");
    --a;
  }
  std::mt19937 rng(715);
  unsigned checks = 0;
  for (unsigned n = 1; n <= Index::limit; ++n) {
    require(Index::eligible(n, args), "missing compact table");
    std::vector<unsigned char> data(n);
    std::vector<unsigned> next(n, ~0u), groups(n, ~0u);
    for (auto& c : data) c = rng() & (255 >> (n % 9));
    Index::prepare(data.data(), n, next.data());
    unsigned key = 0, physical = 0;
    for (unsigned i = 0; i < n; ++i) {
      require(physical < n * 8 && (key & 7) == (physical & 7), "changed XOR order");
      auto& owner = groups[physical >> 3];
      if (owner == ~0u) owner = key >> 3;
      require(owner == (key >> 3), "unrelated rows alias");
      ++checks;
      if (i + 9 < n) {
        key = (((key * 5) << 4) + (data[i + 5] + 1) * 123456791u) & ((1u << 20) - 1);
        physical = next[i];
      } else require(next[i] == ~0u, "update beyond the last insertion");
    }
    std::sort(groups.begin(), groups.end());
    for (unsigned j = 1; j < n && groups[j] != ~0u; ++j)
      require(groups[j] != groups[j - 1], "one logical row was split");
  }
  return checks;
}

int main() try {
  std::printf("short index addresses=%u OK\n", smallRows());
  const auto p = permutations(), b = boundaries(), d = decodeLengths();
  std::printf("LZ77 masks=%u protected boundaries=%u decoded lengths=%u OK\n", p, b, d);
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
