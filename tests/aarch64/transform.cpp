// Test the private preprocessor with independent scalar E8E9 and BWT
// oracles. Separate the caller-owned suffix-array and scratch-array paths.
#include "third_party/divsufsort/divsufsort.h"
namespace libzpaq {
static bool declineBwt = false;
static unsigned requests = 0, refused = 0;
static int checkedBwt(const unsigned char* data, unsigned char* out, int* work, int n) {
  ++requests;
  if (declineBwt) {
    ++refused;
    return -2;
  }
  return divbwt(data, out, work, n);
}
}  // namespace libzpaq
#define divbwt checkedBwt
#include "libzpaq/transforms.cpp"
#undef divbwt
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <random>
#include <stdexcept>
#include <vector>

using namespace libzpaq;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
using Bytes = std::vector<unsigned char>;
static void require(bool value, const char* msg) {
  if (!value) throw std::runtime_error(msg);
}

static void reference(Bytes& x, bool reverse) {
  auto fix = [&](int pos) {
    if ((x[pos] != 232 && x[pos] != 233) || (x[pos + 4] && x[pos + 4] != 255)) return;
    unsigned offset = x[pos + 1] + 256 * x[pos + 2] + 65536 * x[pos + 3];
    offset = reverse ? offset - pos : offset + pos;
    for (int j = 1; j <= 3; ++j) {
      x[pos + j] = offset & 255;
      offset /= 256;
    }
  };
  if (reverse) {
    for (int i = 0; i + 4 < int(x.size()); ++i) fix(i);
  } else {
    for (int i = int(x.size()) - 5; i >= 0; --i) fix(i);
  }
}

static unsigned filters() {
  unsigned count = 0;
  auto verify = [&](const Bytes& entry, unsigned prefix) {
    Bytes expected = entry;
    reference(expected, false);
    Bytes guarded(prefix + entry.size() + 32, 42);
    std::copy(entry.begin(), entry.end(), guarded.begin() + prefix);
    e8e9(guarded.data() + prefix, int(entry.size()));
    require(std::equal(expected.begin(), expected.end(), guarded.begin() + prefix), "forward E8E9");
    std::fill_n(guarded.begin() + prefix, entry.size(), 42);
    require(std::ranges::all_of(guarded, [](unsigned char b) { return b == 42; }),
            "output extends past buffer");
    reference(expected, true);
    require(entry == expected, "inverse filter");
    ++count;
  };
  std::mt19937 rng(714);
  for (unsigned n = 0; n <= 512; ++n) {
    Bytes data(n);
    for (unsigned char& v : data) v = static_cast<unsigned char>(rng());
    for (unsigned k = 0; k < 16; ++k) {
      verify(data, k);
      for (unsigned i = 0; i < n; i += 5) {
        data[i] = 232 + (rng() & 1);
        if (i + 4 < n) data[i + 4] = (rng() & 1) ? 0 : 255;
      }
    }
  }
  for (unsigned offset = 0; offset < 48; ++offset)
    for (unsigned delta = 1; delta < 32; ++delta)
      for (unsigned first : {232, 233})
        for (unsigned second : {232, 233})
          for (unsigned high : {0, 1, 254, 255}) {
            Bytes x(84, 255);
            x[offset + 4] = high;
            x[offset] = first;
            x[offset + delta] = second;
            x[offset + delta + 4] = high ^ 255;
            verify(x, offset % 16);
          }
  return count;
}

static Bytes oracle(const Bytes& x, std::vector<unsigned>& sa) {
  const auto n = unsigned(x.size());
  std::iota(sa.begin(), sa.begin() + n, 0);
  if (n <= 512)
    std::sort(sa.begin(), sa.begin() + n, [&](unsigned i, unsigned j) {
      return std::lexicographical_compare(x.begin() + i, x.end(), x.begin() + j, x.end());
    });
  else
    require(!divsufsort(x.data(), reinterpret_cast<int*>(sa.data()), n), "reference sort");
  unsigned primary = 0;
  Bytes out{n ? x.back() : static_cast<unsigned char>(255)};
  for (unsigned k = 0; k < n; ++k) {
    if (!sa[k]) primary = k + 1;
    out.push_back(sa[k] ? x[sa[k] - 1] : 255);
  }
  for (int k = 0; k < 4; ++k) out.push_back(static_cast<unsigned char>(primary >> (8 * k)));
  return out;
}

static unsigned transforms() {
  std::mt19937 rng(515);
  unsigned count = 0;
  auto check = [&](const Bytes& data, bool filter) {
    Bytes model = data;
    if (filter) reference(model, false);
    std::vector<unsigned> sa(model.size() + 1);
    const auto target = oracle(model, sa);
    for (int pass : {0, 1, 2}) {
      const bool external = pass == 1;
      declineBwt = pass == 2;
      const unsigned before = requests;
      StringBuffer in;
      const Bytes& source = external ? model : data;
      in.write(reinterpret_cast<const char*>(source.data()), int(source.size()));
      int args[9] = {0, filter ? 7 : 3};
      LZBuffer z(in, args, external ? sa.data() : nullptr);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_DIVBWT)
      const bool attempt = !external && !model.empty();
      require(requests == before + attempt, "divbwt selection");
      require(bool(z.bwt) == (attempt && !declineBwt), "divbwt fallback");
#else
      require(requests == before, "non-native selection");
#endif
      require(in.size() == model.size() &&
                  (!in.size() || !std::memcmp(in.data(), model.data(), in.size())),
              "input mutation");
      Bytes got;
      std::array<char, 16385> buf{};
      int step = 0;
      while (got.size() < target.size()) {
        if (step++ % 3 == 0) {
          int v = z.get();
          require(v >= 0 && v <= 255, "short BWT get");
          got.push_back(v);
        } else {
          int n = z.read(buf.data(), 1 + int(rng() % (buf.size())));
          require(n > 0 && unsigned(n) <= buf.size(), "short BWT read");
          got.insert(got.end(), buf.data(), buf.data() + n);
        }
      }
      require(z.read(buf.data(), 1) == 0 && z.get() == -1 && got == target,
              "BWT data, sentinel or index");
      ++count;
    }
  };
  for (unsigned n = 0; n <= 9; ++n) {
    for (unsigned pattern = 0; pattern < (1u << n); ++pattern) {
      Bytes data(n);
      for (unsigned k = 0; k < n; ++k) data[k] = ((pattern >> k) & 1) ? 255 : 0;
      check(data, false);
    }
  }
  for (unsigned n : {0,   1,   2,   3,     4,     5,     6,     15,     16,     17,     129,   256,
                     511, 512, 513, 16383, 16384, 16385, 65537, 131071, 131072, 131073, 262149}) {
    for (int kind = 0; kind < 5; ++kind) {
      Bytes data(n);
      for (unsigned k = 0; k < n; ++k) {
        if (kind == 0) data[k] = 42;
        if (kind == 1) data[k] = static_cast<unsigned char>(rng());
        if (kind == 2) data[k] = (k % 6) ? 255 : 232;
        if (kind == 3) data[k] = k % 127;
        if (kind == 4) data[k] = static_cast<unsigned char>((n - k) % 256);
      }
      check(data, false);
      check(data, true);
    }
  }
  return count;
}

int main() try {
  const auto f = filters(), b = transforms();
  std::printf(
      "E8E9 overlap, alignment and reversal=%u BWT order, sentinel, primary index and caller "
      "array=%u OK\n",
      f, b);
  std::printf("divbwt calls=%u simulated errors=%u OK\n", requests, refused);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
