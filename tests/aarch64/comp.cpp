// Compare every COMP prediction and every component table after each update.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <algorithm>
#include <array>
using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static bool disabled;
static std::uint64_t tableBytes(Predictor& pr) {
  std::uint64_t size = 0;
  for (auto& c : pr.comp) size += c.ht.size() + 4 * c.cm.size() + 2 * c.a16.size();
  return size;
}
struct Pair {
  ZPAQL x, y;
  Predictor a{x}, b{y};
  int n;
  explicit Pair(const std::string& config) {
    location = config;
    ZPAQL p, q;
    Compiler left(config.c_str(), nullptr, x, p, nullptr),
        right(config.c_str(), nullptr, y, q, nullptr);
    n = x.header[6];
    a.init();
    b.init();
    x.rcode_size = -1;
    const jit::ModelPlan plan({&y.header[6], size_t(y.cend - 6)});
    require(bool(plan) && plan.count == unsigned(n), "preflight");
    compare(plan.tableBytes, tableBytes(b), "live table storage");
    sameModel(a, b, n);
  }
  void predict() {
    int ref = a.predict0();
    compare(ref, b.predict(), "prediction");
    require(disabled ? (!b.pcode && b.pcode_size == -1) : b.pcode != nullptr,
            "unexpected COMP route");
    sameModel(a, b, n);
  }
  void train(int bit) {
    a.update0(bit);
    b.update(bit);
    sameModel(a, b, n);
    if (a.c8 == 1) sameVM(x, y);
  }
  void step(int bit) {
    predict();
    train(bit);
  }
};

static void regression() {
  unsigned steps = 0;
  for (int k = 0; k < 64; ++k) {
    const std::string cfg = "comp 4 8 0 0 10 0 const 15 1 cm " + std::to_string(k % 7) +
                            " 255 "
                            "2 icm " +
                            std::to_string(k % 5) + " 3 isse " + std::to_string(k % 6) +
                            " 2 "
                            "4 match " +
                            std::to_string(k % 8) + " " + std::to_string(k % 9) +
                            " "
                            "5 avg 4 3 " +
                            std::to_string(gen() % 256) + " 6 mix2 " + std::to_string(k % 6) +
                            " 1 5 255 255 "
                            "7 mix 3 0 7 24 255 8 sse " +
                            std::to_string(k % 5) +
                            " 7 1 255 9 mix2 0 7 8 24 0 "
                            "hcomp c-- *c=a d=0 hash *d=a d++ hash *d=a halt end";
    Pair p(cfg);
    for (int bit = 0; bit < 2048; ++bit) {
      if (bit % 8 == 0)
        for (int j = 0; j < 10; ++j) p.a.h[j] = p.b.h[j] = gen();
      p.step(bit < 256 ? bit % 2 : gen() % 2);
      ++steps;
    }
  }
  std::printf("COMP %s all 9 components, 64 models, %u predictions and post-training states OK\n",
              disabled ? "fallback" : "native", steps);
}
static void collisions() {
  Pair p("comp 0 0 0 0 2 0 icm 0 1 isse 0 0 hcomp halt end");
  int count = 0;
  for (int first : {1, 16})
    for (int hit = 0; hit < 8; ++hit)
      for (int a : {0, 1, 255})
        for (int b : {0, 1, 255})
          for (int c : {0, 1, 255}) {
            int row = (hit & 1)            ? 0
                      : (hit & 2)          ? 1
                      : (hit & 4)          ? 2
                      : (a <= b && a <= c) ? 0
                      : b < c              ? 1
                                           : 2;
            for (auto pr : {&p.a, &p.b}) {
              pr->c8 = first;
              pr->hmap4 = first == 1 ? 1 : 33;
              for (int j = 0; j < 2; ++j) {
                pr->h[j] = U32(28 - 16 * first);
                auto& table = pr->comp[j].ht;
                std::fill_n(&table[0], table.size(), U8(198));
                for (int i = 0; i < 3; ++i) {
                  table[i * 16] = (hit & (1 << i)) ? 7 : 8;
                  table[i * 16 + 1] = std::array<int, 3>{a, b, c}[i];
                }
              }
            }
            p.predict();
            for (int i = 0; i < 2; ++i) compare(p.b.comp[i].c, size_t(16 * row), "row priority");
            p.train(count++ % 2);
          }
  std::printf("ICM/ISSE %d hits/collisions/ties, first and fifth bits OK\n", count);
}
// With limit zero the very second bit can overflow a signed product.
// Use a 64-bit sum and round to packed units, independent of the JIT mask.
static void zeroCount() {
  for (int first : {0, 1}) {
    Pair p("comp 0 0 0 0 1 0 cm 0 0 hcomp halt end");
    p.step(first);
    compare(p.a.comp[0].cm[0], first ? 0xd553a800u : 0x2aab0000u, "CM first bit");
    p.step(1 - first);
    compare(p.a.comp[0].cm[0], first ? 0x471d8800u : 0xb8e27000u, "CM opposite bit");
  }
  Pair p("comp 0 0 0 0 3 0 const 128 1 cm 0 0 2 sse 0 0 0 0 hcomp halt end");
  for (U32 q = 0; q < 32768; ++q) {
    for (int bit : {0, 1}) {
      const U32 start = (q << 17) | ((q & 127u) << 10);
      for (auto* pr : {&p.a, &p.b}) {
        pr->c8 = pr->hmap4 = 1;
        pr->comp[1].cm[0] = start;
        std::fill_n(&pr->comp[2].cm[0], 32, start);
      }
      p.predict();
      const auto index = p.a.comp[2].cxt;
      const auto error = std::int64_t(bit) * 32767 - q;
      const auto sum = std::int64_t(start) + error * 87380;
      const U32 expected = U32(sum / 1024 * 1024);
      p.train(bit);
      compare(p.a.comp[1].cm[0], expected, "CM packed update");
      compare(p.a.comp[2].cm(index), expected, "SSE packed update");
    }
  }
  std::puts("CM/SSE zero count, both bit orders and 65536 packed updates each OK");
}

static void bounds() {
  for (int limit : {0, 1, 17, 255}) {
    Pair p("comp 0 0 0 0 3 0 const 88 1 cm 0 " + std::to_string(limit) + " 2 sse 0 0 0 " +
           std::to_string(limit) + " hcomp halt end");
    for (int pq : {-2048, -993, -992, -991, -961, -960, -929, -928, -1, 0, 1, 990, 991, 992, 2047})
      for (int shift : {-1, 0, 1}) {
        int value = std::clamp(limit * 4 + shift, 0, 1023);
        for (auto pr : {&p.a, &p.b}) {
          pr->c8 = 1;
          pr->hmap4 = 1;
          pr->p[0] = pq;
          pr->h[1] = pr->h[2] = 0xffffffffu;
          pr->comp[1].cm[0] = 0x80000000u | value;
          for (int k = 0; k < 32; ++k) pr->comp[2].cm[k] = U32((14000 + 100 * k) << 17) | value;
        }
        p.predict();
        size_t expected = (std::clamp(pq + 992, 0, 1983) + 32) / 64;
        compare(p.b.comp[2].cxt, expected, "SSE interpolation");
        p.train(pq & 1);
        U32 after = value + (value < limit * 4);
        compare(p.b.comp[1].cm[0] & 1023u, after, "CM count");
        compare(p.b.comp[2].cm[expected] & 1023u, after, "SSE count");
      }
  }
  Pair ring("comp 0 0 0 0 1 0 match 0 3 hcomp halt end");
  for (auto pr : {&ring.a, &ring.b}) {
    auto& m = pr->comp[0];
    m.limit = 7;
    m.a = 255;
    m.b = 3;
    m.cxt = 7;
    m.ht[4] = 1;
  }
  ring.step(1);
  compare(ring.b.comp[0].limit, size_t(0), "MATCH ring wrap");
  compare(ring.b.comp[0].a, size_t(255), "MATCH saturated length");
  for (int i = 0; i < 8192; ++i) ring.step(i < 4096 ? 0 : gen() & 1);
  Pair mixed(
      "comp 0 0 0 0 5 0 const 0 1 const 255 2 mix2 0 0 1 255 0 3 mix 2 0 3 255 0 4 avg 2 3 255 "
      "hcomp halt end");
  for (int i = 0; i < 512; ++i) {
    for (auto pr : {&mixed.a, &mixed.b}) {
      pr->comp[2].a16[0] = i & 1 ? 65535 : 0;
      pr->p[0] = i & 1 ? 2047 : -2048;
      pr->p[1] = i & 1 ? -2048 : 2047;
      pr->h[3] = 0xffffffffu;
      pr->comp[3].cm[9] = i & 1 ? 524287 : U32(-524288);
    }
    mixed.step((i / 2) & 1);
    compare(mixed.b.comp[3].cxt, size_t(9), "zero mask");
  }
  std::puts("CM/SSE 180 boundary points, MATCH wrap and saturation, MIX/MIX2 clamps OK");
}
static void limits() {
  using E = jit::ModelIssue;
  int emitted = 0, refused = 0;
  auto inspect = [&](Bytes model, E issue) {
    const auto used = jit::arena().used();
    jit::ModelPlan plan(model);
    require(plan.issue == issue, "wrong eligibility");
    int offset = 0;
    try {
      auto words = jit::ModelCompiler().build(model, offset);
      require(issue == E::none && !words.empty() && offset > 0, "unexpected emission");
      ++emitted;
    } catch (jit::Rejection reason) {
      require(issue != E::none && reason == jit::Rejection::program, "unexpected refusal");
      ++refused;
    }
    require(used == jit::arena().used(), "preflight published image");
  };
  inspect({}, E::structure);
  inspect({0, 0}, E::structure);
  inspect({1, 0, 0}, E::component);
  inspect({1, CM, 32, 0}, E::structure);
  inspect({1, CONS, 1, 2, 0}, E::structure);
  inspect({1, CM, 33, 0, 0}, E::dimension);
  inspect({1, ICM, 27, 0}, E::dimension);
  inspect({1, MATCH, 33, 0, 0}, E::dimension);
  inspect({1, MATCH, 0, 33, 0}, E::dimension);
  inspect({1, MATCH, 32, 31, 0}, E::backendWidth);
  inspect({2, CONS, 0, ISSE, 27, 0, 0}, E::backendWidth);
  inspect({2, CONS, 0, SSE, 28, 0, 0, 1, 0}, E::backendWidth);
  inspect({2, CONS, 0, SSE, 0, 0, 5, 1, 0}, E::limits);
  inspect({1, ISSE, 1, 0, 0}, E::dependency);
  inspect({1, AVG, 0, 0, 1, 0}, E::dependency);
  inspect({2, CONS, 0, MIX2, 0, 0, 1, 1, 0, 0}, E::dependency);
  inspect({2, CONS, 0, MIX, 0, 0, 2, 1, 1, 0}, E::dependency);
  inspect({2, CONS, 0, MIX, 0, 0, 0, 1, 1, 0}, E::dependency);
  inspect({2, CONS, 0, SSE, 0, 1, 0, 1, 0}, E::dependency);
  inspect({1, CM, 32, 255, 0}, E::none);
  inspect({1, MATCH, 32, 30, 0}, E::none);
  inspect({1, ICM, 26, 0}, E::none);
  inspect({2, CONS, 0, ISSE, 26, 0, 0}, E::none);
  inspect({2, CONS, 0, SSE, 27, 0, 255, 255, 0}, E::none);
  inspect({2, CONS, 0, MIX, 32, 0, 1, 255, 255, 0}, E::none);
  inspect({2, CONS, 0, MIX2, 32, 0, 0, 255, 0, 0}, E::none);
  // Maximal dependency index with tiny tables exercises real prediction and update.
  std::string cfg = "comp 0 0 0 0 255 0 const 128";
  for (int i = 1; i < 255; ++i)
    cfg += " " + std::to_string(i) + " mix2 0 " + std::to_string(i - 1) + " 0 255 0";
  Pair many(cfg + " hcomp halt end");
  for (int i = 0; i < 32; ++i) many.step(i & 1);
  std::printf(
      "COMP header-only, no table allocation: rejected=%d emitted=%d. Live components=255 OK\n",
      refused, emitted);
}

static void promotion() {
#if !defined(ZPAQ_A64_IMMEDIATE)
  Pair p("comp 0 0 0 0 2 0 icm 0 1 isse 0 0 hcomp halt end");
  p.b.initForCodec();
  require(p.b.pcode_size < -1, "codec should defer a short model");
  int count = 0;
  do {
    const int input = gen() & 1;
    compare(p.a.predict0(), p.b.predict(), "promotion probability");
    require(!p.b.pcode, "premature promotion");
    p.train(input);
    require(++count < 1000000, "promotion missing");
  } while (p.b.pcode_size < -1);
  for (int bit = 0; bit < 1024; ++bit) p.step(gen() & 1);
  std::printf("COMP codec promotion after %d bits, full state OK\n", count);
#endif
}
static void imageLimit() {
  // More scalar MIX instructions than fit in an image, but very little data.
  std::string cfg = "comp 0 0 0 0 255 0 const 170";
  for (int i = 1; i < 255; ++i)
    cfg += " " + std::to_string(i) + " mix 0 0 " + std::to_string(i) + " 24 255";
  Pair p(cfg + " hcomp halt end");
  p.y.rcode_size = -1;
  const auto used = jit::arena().used();
  for (int bit = 0; bit < 16; ++bit) {
    compare(p.a.predict0(), p.b.predict(), "oversized prediction");
    require(!p.b.pcode && p.b.pcode_size == -1, "oversized code bound");
    sameModel(p.a, p.b, p.n);
    p.train(bit & 1);
  }
  compare(used, jit::arena().used(), "no partial image for oversized model");
  std::puts("COMP oversized MIX image rejected before prediction, fallback state OK");
}
static void abiAndIsolation() {
  if (disabled) return;
  const std::string cfg =
      "comp 0 0 0 0 4 0 icm 1 1 isse 0 0 2 cm 3 4 3 mix 1 0 3 24 255 hcomp halt end";
  Pair u(cfg), v(cfg);
  auto& b = u.b;
  u.predict();
  AbiArgs args{
      std::uintptr_t(b.comp),           std::uintptr_t(b.p),        std::uintptr_t(b.h),   1, 1,
      std::uintptr_t(b.squasht + 2048), std::uintptr_t(b.stretcht), std::uintptr_t(b.dt2k)};
  std::uintptr_t result = 0;
  require(!zpaq_test_abi(b.pcode, args.data(), &result), "prediction ABI");
  compare(int(result), u.a.predict0(), "ABI prediction");
  sameModel(u.a, b, u.n);
  args[6] = std::uintptr_t(b.st.ns);
  args[7] = std::uintptr_t(b.dt);
  require(!zpaq_test_abi(b.pcode + b.pcode_size, args.data(), &result), "training ABI");
  u.a.update0(1);
  b.c8 = 3;
  b.hmap4 = 3;
  sameModel(u.a, b, u.n);
  v.b.pcode = b.pcode;
  v.b.pcode_size = b.pcode_size;
  for (int i = 0; i < 4096; ++i) {
    u.step(i % 3 == 0);
    v.step(i % 5 == 0);
    sameModel(u.a, u.b, u.n);
    sameModel(v.a, v.b, v.n);
  }
  require(&u.b.comp[0].ht[0] != &v.b.comp[0].ht[0], "shared table storage");
  std::puts("COMP prediction and training ABI, shared image with independent tables OK");
}
int main(int argc, char** argv) {
  disabled = argc == 2 && std::string(argv[1]) == "--denied";
  regression();
  collisions();
  zeroCount();
  bounds();
  limits();
  promotion();
  imageLimit();
  abiAndIsolation();
}
