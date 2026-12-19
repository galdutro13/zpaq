// Compare each generated image with the ARM-07 scalar image and the interpreter.
#include "mix.hpp"
#include <sys/mman.h>
#include <unistd.h>
#include <array>
#include <algorithm>
using namespace mix_test;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}

struct GuardedRow {
  size_t page = size_t(sysconf(_SC_PAGESIZE));
  char* mapping =
      static_cast<char*>(mmap(nullptr, 3 * page, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0));
  U32* data = nullptr;
  U32* before = nullptr;
  U32* after = nullptr;
  static constexpr U32 marker = 0xac1d37c5;
  GuardedRow() {
    require(mapping != MAP_FAILED && page >= 4096, "guard pages");
    require(!mprotect(mapping + page, page, PROT_READ | PROT_WRITE), "writable row");
  }
  ~GuardedRow() { munmap(mapping, 3 * page); }
  U32* place(int width, int side) {
    // Put each endpoint adjacent to a protected page, alternating by row.
    auto* first = reinterpret_cast<U32*>(mapping + page);
    auto* last = reinterpret_cast<U32*>(mapping + 2 * page);
    data = side ? first : last - width;
    before = side ? nullptr : data - 1;
    after = side ? data + width : nullptr;
    if (before) *before = marker;
    if (after) *after = marker;
    return data;
  }
  void check() const {
    require((!before || *before == marker) && (!after || *after == marker), "MIX row overrun");
  }
};
struct Loan {
  Array<U32>& row;
  U32* original;
  explicit Loan(Array<U32>& row) : row(row), original(row.data) {}
  ~Loan() { row.data = original; }
};
int main() {
  GuardedRow guard;
  size_t tests = 0;
  for (int width = 1; width <= 254; ++width) {
    const auto cfg = model(width);
    location = "MIX width=" + std::to_string(width);
    ZPAQL x, y, p, q;
    Compiler left(cfg.c_str(), nullptr, x, p, nullptr), right(cfg.c_str(), nullptr, y, q, nullptr);
    Predictor a(x), b(y);
    a.init();
    b.init();
    x.rcode_size = y.rcode_size = -1;
    Images images(y);
    auto& actual = b.comp[width].cm;
    Loan loan(actual);
    std::array<U32, 254> weights{}, scalarResult{};
    int scalarPrediction = 0;
    for (int r = 0; r < 128; ++r) {
      for (int k = 0; k < width; ++k) {
        a.p[k] = r < 3 ? ((k & 1) ? -2048 : 2047) : int(gen() % 4096) - 2048;
        int wt = r < 3 ? (k % 3 == 0   ? -524288
                          : k % 3 == 1 ? 524287
                                       : 0)
                       : int(gen() % 1048576) - 524288;
        a.comp[width].cm[k] = weights[k] = U32(wt);
      }
      const auto c8 = a.c8, hmap = a.hmap4;
      a.p[width + 1] = 0x5138c3;
      const int expected = a.predict0();
      a.update0(r & 1);
      actual.data = guard.place(width, r % 2);
      for (size_t i = 0; i < count; ++i) {
        images.select(b, i);
        b.c8 = c8;
        b.hmap4 = hmap;
        b.p[width + 1] = 0x5138c3;
        std::copy_n(a.p, width, b.p);
        std::copy_n(weights.data(), width, actual.data);
        int prediction = b.predict();
        if (i == 0) scalarPrediction = prediction;
        require(prediction == expected && prediction == scalarPrediction, "MIX probability");
        compareData(a.p, b.p, 256, "MIX predictions and sentinels");
        compareData(weights.data(), actual.data, width, "prediction changed weights");
        guard.check();
        b.update(r & 1);
        compare(b.c8, a.c8, "c8");
        compare(b.hmap4, a.hmap4, "hmap4");
        compareData(a.h, b.h, 256, "MIX hash state");
        compareData(a.p, b.p, 256, "MIX p[] after training");
        compareData(&a.comp[width].cm[0], actual.data, width, "MIX trained weights");
        if (!i)
          std::copy_n(actual.data, width, scalarResult.data());
        else
          compareData(scalarResult.data(), actual.data, width, "scalar/NEON training");
        guard.check();
        ++tests;
      }
    }
    sameModel(a, b, width + 1);
    sameVM(x, y);
  }
  require(tests == 32512 * count, "width coverage");
  std::printf(
      "MIX widths=1..254 rows=32512 variants=%zu comparisons=%zu CSSC=%d arena=%zu both guarded "
      "ends OK\n",
      count, tests, int(jit::hasCssc()), jit::arena().used());
}
