// Admission, transitions and bounded failures. One executable per cache state.
#include "observe.hpp"
#include "libzpaq/aarch64/policy.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <array>
#include <limits>
#include <string_view>
using namespace observer;
namespace jit = libzpaq::a64;
namespace choice = jit::policy;
using choice::Tier;
using choice::Unit;
using jit::Presence;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}

static void thresholds() {
  using namespace choice;
  location = "thresholds";
  static_assert(lazyWork(0, SIZE_MAX) == 0);
  static_assert(lazyWork(32768, 0) == 32768 && lazyWork(640, 640) == 640);
  static_assert(lazyWork(640, 640 + 4) == 641);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LOCAL_PC)
  static_assert(lazyWork(640, 640 + 3) == 641);
  static_assert(lazyWork(640, 4 * 640) == 1280);
  static_assert(lazyWork(640, 4 * 640 + 5) == 1280);
  static_assert(lazyWork(640, 4 * 640 + 6) == 1281);
  static_assert(lazyWork(640, SIZE_MAX) == 1280 + 20 * 640 / 6);
  static_assert(lazyWork(limit - 1, SIZE_MAX) == limit);
#else
  static_assert(lazyWork(640, 640 + 3) == 640);
  static_assert(lazyWork(640, 4 * 640) == 1120);
#endif
  static_assert(lazyWork(640, SIZE_MAX) == lazyWork(640, 24 * 640));
  static_assert(lazyWork(limit, SIZE_MAX) == limit);
  constexpr Estimate weak{{0, -5}, {0, 0}};
  static_assert(choose(limit, weak, Presence::hit, Presence::hit).threshold == never);
  constexpr Estimate exact{{400, 10}, {5400, 20}};
  static_assert(choose(100, exact, Presence::warm, Presence::warm).tier == Tier::interpreted);
  static_assert(choose(101, exact, Presence::warm, Presence::warm).tier == Tier::direct);
  static_assert(choose(501, exact, Presence::warm, Presence::warm).tier == Tier::optimized);
  static_assert(choose(500, exact, Presence::warm, Presence::warm).tier == Tier::direct);
  static_assert(delay(never) == stay && delay(5, 8) == -41 && delay(0) == 0);
  unsigned count = 0;
  for (auto unit : {Unit::post, Unit::context, Unit::encode, Unit::decode}) {
    for (auto len : {3u, 5u, 22u, 85u, 201u, 65535u}) {
      for (auto k : {1u, 2u, 8u, 31u, 255u}) {
        auto cost = estimate(unit, k, len);
        for (auto a : {Presence::hit, Presence::cold, Presence::warm, Presence::full})
          for (auto b : {Presence::hit, Presence::cold, Presence::warm, Presence::full}) {
            const auto n = choose(0, cost, a, b).threshold;
            if (n == never) {
              require(choose(limit, cost, a, b).tier == Tier::interpreted,
                      "zero economy or full cache");
              continue;
            }
            require(n >= 1 && n < limit, "bounded threshold");
            require(choose(n - 1, cost, a, b).tier == Tier::interpreted, "premature decision");
            const auto result = choose(n, cost, a, b);
            require(result.tier != Tier::interpreted && result.net > 0, "missed boundary");
            require(choose(n, cost, a, b).net == result.net, "non-reproducible decision");
            ++count;
          }
      }
    }
  }
  Recurrence history;
  Bytes x{1, 2, 3}, y{1, 2, 4};
  for (unsigned factor : {1, 8, 16, 16, 16, 16})
    compare(history.forecast(Unit::encode, x, 300), factor * 300, "reuse");
  compare(history.forecast(Unit::decode, x, 300), 300u, "cross direction");
  compare(history.forecast(Unit::encode, y, 300), 300u, "different model");
  compare(history.forecast(Unit::encode, Bytes(513), 300), 300u, "long key");
  std::printf("thresholds=%u strict equality, zero/negative savings, ties, recurrence OK\n", count);
}
constexpr char cfg[] =
    "comp 4 8 0 0 2 0 icm 3 1 isse 2 0 hcomp c-- *c=a d=0 hash *d=a d++ hash *d=a halt end";
struct Machine {
  ZPAQL z;
  Machine() {
    ZPAQL p;
    Compiler compile(cfg, nullptr, z, p, nullptr);
  }
};
static void runTier(Predictor& pr, unsigned direction, Tier tier) {
  auto& z = pr.z;
  require(pr.c8 == 1 && pr.hmap4 == 1, "transition in a partial byte");
  z.rcode = nullptr;
  z.rcode_size = -1;
  pr.pcode = nullptr;
  pr.pcode_size = -1;
  if (tier == Tier::interpreted) return;
  z.bindVm(tier == Tier::direct ? -1 : 127);
  if (tier == Tier::direct) {
    pr.bindPredictor();
    pr.pcode_size |= jit::compact;
  } else {
    pr.pcode_size = 0;
    require(pr.bindByte(direction), "fused transition unavailable");
  }
  require(pr.pcode && z.rcode, "both native");
}
static void switching() {
  constexpr int count = 17;
  Bytes symbols(count);
  for (auto& v : symbols) v = U8(gen());
  int calls = 0;
  for (auto before : {Tier::interpreted, Tier::direct, Tier::optimized}) {
    for (auto after : {Tier::interpreted, Tier::direct, Tier::optimized}) {
      for (int cut = 0; cut <= count; ++cut) {
        location = "switch " + std::to_string(unsigned(before)) + "/" +
                   std::to_string(unsigned(after)) + " at " + std::to_string(cut);
        Machine x, y;
        Encoder a(x.z), b(y.z);
        StringBuffer s(1024), t(1024);
        for (auto* out : {&s, &t}) {
          out->put(0);
          out->resize(0);
        }
        a.out = &s;
        b.out = &t;
        a.init();
        b.init();
        runTier(a.pr, 1, Tier::interpreted);
        runTier(b.pr, 1, before);
        for (int k = 0; k <= count; ++k) {
          if (k == cut) runTier(b.pr, 1, after);
          int c = k == count ? -1 : symbols[k];
          a.compress(c);
          b.compress(c);
          sameEncoder(a, b, s, t);
          sameVM(x.z, y.z);
          sameModel(a.pr, b.pr, 2);
          ++calls;
        }
        for (int j = 0; j < 36; ++j) {
          s.put(0);
          t.put(0);
        }
        Machine u, v;
        Decoder l(u.z), r(v.z);
        l.in = &s;
        r.in = &t;
        l.init();
        r.init();
        runTier(l.pr, 2, Tier::interpreted);
        runTier(r.pr, 2, before);
        for (int k = 0; k <= count; ++k) {
          if (k == cut) runTier(r.pr, 2, after);
          int ref = l.decompress();
          compare(ref, r.decompress(), "decoded");
          compare(ref, k == count ? -1 : int(symbols[k]), "source");
          sameDecoder(l, r);
          sameVM(u.z, v.z);
          sameModel(l.pr, r.pr, 2);
          ++calls;
        }
        ZPAQL z, w;
        StringBuffer f, g;
        for (auto* m : {&z, &w}) {
          program(*m, {57, 1, 57, 56, 0}, true);
          m->outbuf.resize(7);
        }
        z.output = &f;
        w.output = &g;
        auto select = [&](Tier tier) {
          if (tier == Tier::interpreted) {
            w.rcode = nullptr;
            w.rcode_size = -1;
          } else {
            w.bindVm(tier == Tier::direct ? -1 : 127);
            require(w.rcode, "post image");
          }
        };
        select(before);
        for (int k = 0; k <= count; ++k) {
          if (k == cut) select(after);
          U32 c = k == count ? ~0u : symbols[k];
          z.run0(c);
          w.run(c);
          sameVM(z, w);
          compare(f.size(), g.size(), "post size");
          compareData(f.c_str(), g.c_str(), f.size(), "post result");
          ++calls;
        }
      }
    }
  }
  std::printf("transitions=%d 9 tier pairs at every byte, HALT and final boundary OK\n", calls);
}

#if ZPAQ_A64_POLICY == 3
static void unknown() {
  location = "unknown length after previous segments";
  Machine x, y;
  Encoder a(x.z), b(y.z);
  StringBuffer s, t;
  a.out = &s;
  b.out = &t;
  a.init();
  b.init();
  runTier(a.pr, 1, Tier::interpreted);
  const auto price = choice::estimate(Unit::encode, 2, y.z.hend - y.z.hbegin);
  const auto wait = 2 * choice::choose(0, price, Presence::cold, Presence::cold).threshold;
  compare(b.pr.pcode_size, choice::delay(wait, 8), "unknown budget");
  for (unsigned i = 0; i <= wait; ++i) {
    const int v = int(gen() & 255);
    a.compress(v);
    b.compress(v);
    require((i < wait) == !b.pr.pcode, "unexpected promotion in byte");
    if (i + 2 >= wait || i % 1024 == 0) {
      sameModel(a.pr, b.pr, 2);
      sameVM(x.z, y.z);
      sameEncoder(a, b, s, t);
    }
  }
  a.compress(-1);
  b.compress(-1);
  sameEncoder(a, b, s, t);
  require(b.pr.pcode && y.z.rcode, "unknown length did not promote");
  std::printf("unannounced input, %u complete bytes before promotion OK\n", wait);
}
static void reuse() {
  location = "compact to fused";
  Machine x, y;
  Encoder a(x.z), b(y.z);
  StringBuffer s, t;
  a.out = &s;
  b.out = &t;
  a.init();
  b.init();
  runTier(a.pr, 1, Tier::interpreted);
  auto first = jit::codeCache().snapshot();
  b.pr.offer(1, 65536, false);
  require(b.pr.pcode && (b.pr.pcode_size & jit::compact), "compact not bound");
  for (int k = 0; k < 80; ++k) {
    if (k == 27) b.pr.offer(1, 65536, true);
    a.compress(k * 3);
    b.compress(k * 3);
    sameEncoder(a, b, s, t);
    sameModel(a.pr, b.pr, 2);
    sameVM(x.z, y.z);
  }
  require((b.pr.pcode_size & jit::encodeByte) != 0, "upgrade failed");
  auto later = jit::codeCache().snapshot();
  require(later.hits > first.hits, "no reuse of identical keys");
  auto saved = b.pr.pcode;
  b.pr.predict();
  b.pr.update(1);
  b.pr.offer(1, 65536, true);
  require(b.pr.pcode == saved && jit::codeCache().snapshot().lookups == later.lookups,
          "mid-byte lookup");
  std::puts("direct predictor upgraded without replay, hits and partial byte OK");
}
static void hints() {
  location = "bounded decoder hint";
  Machine x;
  Decoder d(x.z);
  d.init();
  for (std::string comment :
       {"", "0", "not a size", "4096", "4096 jDC", "4096x", "123456789123456789"}) {
    std::string header(1, 0);
    header += comment;
    header.append(2, 0);
    d.rpos = U32(header.size());
    d.wpos = d.rpos + 1000;
    std::memcpy(&d.buf[0], header.data(), header.size());
    const size_t expected = comment == "4096" || comment == "4096 jDC" ? 4096 : 0;
    compare(d.originalSizeHint(), expected, "invalid or excessive comment");
    auto n = d.estimateSymbols(-1, true);
    require(n <= 24000 && (n == 1000 || n == 4096 || n == 24000), "invalid mark");
    require(d.estimateSymbols(1, true) <= 1 && d.estimateSymbols(0, true) == 0, "partial cap");
    require(d.estimateSymbols(-1, false) == 1000 && d.rpos == header.size(), "header read effect");
  }
  for (int n = 0; n < 4; ++n) {
    d.rpos = d.wpos = n;
    require(d.estimateSymbols(-1, true) == 0 && !d.originalSizeHint(), "empty lookahead");
  }
  for (std::string suffix : {"", " size"}) {
    std::string text(1, 0);
    text += "99999999" + suffix;
    text.append(2, 0);
    d.rpos = U32(text.size());
    d.wpos = d.rpos + 1;
    std::memcpy(&d.buf[0], text.data(), text.size());
    compare(d.originalSizeHint(), size_t(choice::limit), "saturated hint");
    compare(d.estimateSymbols(-1, true), size_t(24), "visible cap");
  }
  std::puts("nine comment hints, empty refills, partial request limits OK");
}
#endif

#if ZPAQ_A64_POLICY == 3
static void refused(bool full) {
  location = full ? "no executable slots" : "no permission";
  auto& store = jit::arena();
  if (full) {
    require(store.reserved() == jit::Arena::maxBytes, "missing arena");
    jit::Words page(65536, 0xd65f03c0);  // return
    while (store.used() < store.reserved()) require(bool(store.publish(page)), "capacity setup");
  } else
    require(!store.reserved(), "denial not active");
  Machine x, y;
  Encoder a(x.z), b(y.z);
  StringBuffer s(4096), t(4096);
  a.out = &s;
  b.out = &t;
  s.put(0);
  s.resize(0);
  t.put(0);
  t.resize(0);
  a.init();
  b.init();
  runTier(a.pr, 1, Tier::interpreted);
  size_t attempts = 0;
  for (int i = 0; i < 4096; ++i) {
    if (!(i % 7)) b.pr.offer(1, 65536, true);
    const int v = int(gen() & 255);
    a.compress(v);
    b.compress(v);
    if (!i) attempts = jit::codeCache().snapshot().failed;
    require(attempts && attempts <= 3 && attempts == jit::codeCache().snapshot().failed,
            "repeated native failure");
    require(!b.pr.pcode && !y.z.rcode, "unexpected image");
    sameEncoder(a, b, s, t);
    sameModel(a.pr, b.pr, 2);
    sameVM(x.z, y.z);
  }
  std::printf("%s, %zu failures before stable fallback over 4096 bytes OK\n", location.c_str(),
              attempts);
}
#endif
static void configured() {
  Machine x, y;
  Encoder a(x.z), b(y.z);
  StringBuffer s(65536), t(65536);
  a.out = &s;
  b.out = &t;
  a.init();
  b.init();
  runTier(a.pr, 1, Tier::interpreted);
#if ZPAQ_A64_POLICY == 3
  b.pr.offer(1, 65536, true);
#endif
  for (int i = 0; i < 4096; ++i) {
    const int v = int(gen() & 255);
    a.compress(v);
    b.compress(v);
    sameEncoder(a, b, s, t);
    sameModel(a.pr, b.pr, 2);
    sameVM(x.z, y.z);
  }
  a.compress(-1);
  b.compress(-1);
  sameEncoder(a, b, s, t);
#if ZPAQ_A64_POLICY == 0
  require(!b.pr.pcode && !y.z.rcode, "interpreter policy");
#elif ZPAQ_A64_POLICY == 1
  require(b.pr.pcode && y.z.rcode && (b.pr.pcode_size & 3) == 0, "direct policy");
#elif ZPAQ_A64_POLICY == 2 || ZPAQ_A64_POLICY == 3
  require(b.pr.pcode && y.z.rcode && (b.pr.pcode_size & 3) == 1, "optimized policy");
#else
  require(!b.pr.pcode && b.pr.pcode_size < -1, "legacy policy");
#endif
  std::printf("policy=%d compared 4096 symbols OK\n", ZPAQ_A64_POLICY);
}
int main(int argc, char** argv) try {
  thresholds();
#if ZPAQ_A64_POLICY == 3
  if (argc == 2) {
    refused(std::string_view(argv[1]) == "full");
    return 0;
  }
  switching();
  unknown();
  reuse();
  hints();
#endif
  configured();
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
