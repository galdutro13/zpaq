// One process per pressure limit. No cache action may modify adaptive state.
#include "observe.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <barrier>
#include <set>
#include <exception>
#include <thread>
#include <sys/resource.h>

using namespace observer;
namespace jit = libzpaq::a64;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static long long tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
static long rss() {
  rusage r{};
  getrusage(RUSAGE_SELF, &r);
  return r.ru_maxrss;
}

static void modelKeys() {
  using jit::Word;
  std::set<std::array<Word, 4>> keys;
  // Omit inactive parameters. Branch selection only affects decoding,
  // and the matched pair is never selected outside a fused CSSC entry.
  for (Word mode = 0; mode <= 3; ++mode)
    for (Word mix = 0; mix <= Word(jit::MixKernel::automatic); ++mix)
      for (Word early = 0; early < 4; ++early)
        for (Word history = 0; history < 4; ++history)
          for (Word flags = 0; flags < 32; ++flags) {
            jit::ModelOptions o;
            o.fusion = mode;
            o.early = early;
            o.history = history;
            o.mix = jit::MixKernel(mix);
            o.vectorTail = bool(flags & 1);
            o.immediate = bool(flags & 2);
            o.cssc = bool(flags & 4);
            o.pair = bool(flags & 8);
            o.branchDecode = bool(flags & 16);
            if ((o.pair && (!mode || !jit::hasCssc())) ||
                (o.branchDecode && !(mode & jit::decodeByte)))
              continue;
            for (Word kind = 0; kind < (o.pair ? 3u : 1u); ++kind) {
              o.program = jit::PairProgram(kind);
              require(o.valid(), "unexpected invalid paired policy");
              auto id = jit::modelTarget(o);
              require(keys.insert({Word(id.entry), id.isa, id.options, id.fusion}).second,
                      "two COMP policies have the same key");
            }
          }

  Bytes header{2, CONS, 128, MIX, 8, 0, 1, 24, 255, 0};
  jit::ModelOptions o;
  o.fusion = 3;
  o.early = 1;
  o.history = 0;
  o.mix = jit::MixKernel::scalar;
  o.pair = true;
  o.branchDecode = true;
  o.cssc = false;
  o.vectorTail = true;
  const auto base = jit::compileModel(header, o);
  require(bool(base), "cache COMP control");
  auto other = o;
  other.cssc = true;
  const auto specialized = jit::compileModel(header, other);
  require(bool(specialized), "cache COMP CSSC");
  if (jit::hasCssc()) {
    require(base.start != specialized.start &&
                (base.bytes != specialized.bytes ||
                 std::memcmp(base.start, specialized.start, base.bytes)),
            "shared image for distinct MIX instructions");
  }
  for (int field = 0; field < 4; ++field) {
    auto bad = o;
    // Deliberately overlap the bit fields used to pack a valid key.
    if (field == 0) {
      bad.fusion = 7;
      bad.early = 0;
    }
    if (field == 1) {
      bad.early = 5;
      bad.branchDecode = false;
    }
    if (field == 2)
      bad.history = 1u << 26;
    if (field == 3) {
      bad.mix = jit::MixKernel(16);
      bad.vectorTail = false;
    }
    jit::CacheReport info;
    require(!jit::compileModel(header, bad, &info) && info.reason == jit::Decline::build,
            "invalid option reused cached image");
  }
  std::printf("COMP cache policies=%zu distinct, 4 invalid policies rejected OK\n",
              keys.size());
}

static void collisions() {
  jit::CodeCache cache(true);
  Bytes p{0, 1, 2, 0}, m{1, 0, 3, 4};
  jit::CacheKey k{{}, p, m};
  auto make = [](int&) {
    jit::Assembler a;
    a.movz(jit::WReg(0), jit::Imm16(41));
    a.ret();
    return a.finish();
  };
  const auto used = jit::arena().used();
  jit::CacheReport info;
  try {
    cache.get(k, [](int&) -> jit::Words { throw std::bad_alloc(); }, &info);
    fail("accepted failed compilation");
  } catch (const std::bad_alloc&) {
  }
  require(info.reason == jit::Decline::build, "failed compile report");
  require(!cache.get(k, make, &info, jit::CopyMode::interrupt) &&
              info.reason == jit::Decline::publication,
          "interrupt leaked");
  require(!cache.snapshot().installed && used == jit::arena().used(), "partial commit");
  auto first = cache.get(k, make);
  auto change = [&](jit::CacheKey key) {
    auto result = cache.get(key, make);
    require(result && !result.hit && result.start != first.start, "collision false hit");
    auto retry = cache.get(key, make);
    require(retry.hit && result.start == retry.start, "duplicate publish");
  };
  require(first && !first.hit, "retry not installed");
  for (auto field : {&jit::Target::mb, &jit::Target::hb, &jit::Target::abi,
                     &jit::Target::revision, &jit::Target::isa, &jit::Target::options,
                     &jit::Target::registers, &jit::Target::fusion}) {
    auto key = k;
    ++(key.target.*field);
    change(key);
  }
  for (auto kind : {jit::EntryKind::postprocessor, jit::EntryKind::predictor,
                    jit::EntryKind::encode, jit::EntryKind::decode, jit::EntryKind::batch}) {
    auto key = k;
    key.target.entry = kind;
    change(key);
  }
  for (auto* s : {&p, &m}) {
    for (U8& x : *s) {
      x ^= 0x40;
      change(k);
      x ^= 0x40;
    }
  }
  auto key = k;
  key.program = key.program.first(3);
  change(key);
  key = k;
  key.model = key.model.first(3);
  change(key);
  auto copy = p;
  key = k;
  key.program = copy;
  auto old = cache.get(key, make);
  require(old.hit && old.start == first.start && jit::invoke<U32 (*)()>(old.start) == 41,
          "original image");
  auto stats = cache.snapshot();
  require(stats.failed == 2 && stats.installed == 24 && stats.hits == 24 && stats.probes >= 500,
          "collision count");
  std::printf("collisions entries=%zu hits=%zu probes=%zu partial=0 failed=%zu OK\n",
              stats.installed, stats.hits, stats.probes, stats.failed);
}
struct Worker {
  ZPAQL x, y;
  Predictor ref{x}, test{y};
  jit::CacheReport cm, vm;
  jit::Image a, b;
  Bytes bits;
  std::vector<int> predictions;
  long long first = 0, hot = 0;
  U32 checksum = 0;
  Worker(int index, int method, size_t count) : bits(count), predictions(count) {
    std::mt19937 rng(501 + index);
    for (auto& x : bits)
      x = rng() & 1;
    const auto config =
        "comp 4 5 0 0 3 0 cm 6 " + std::to_string(5 + method) +
        " 1 icm 4 2 mix2 3 0 1 24 255 hcomp c-- *c=a b= " + std::to_string(7 + method) +
        " a+=b hash *d=a d++ hashd d=0 halt end";
    ZPAQL u, v;
    Compiler c(config.c_str(), nullptr, x, u, nullptr),
        d(config.c_str(), nullptr, y, v, nullptr);
    ref.init();
    test.init();
    x.rcode_size = -1;
  }
  void bind() {
    auto start = tick();
    a = jit::compileModel({&y.header[6], size_t(y.cend - 6)}, {}, &cm);
    b = jit::compileVm({&y.header[y.hbegin], size_t(y.hend - y.hbegin)}, 5, 4, nullptr, false,
                       &vm);
    first = tick() - start;
    test.pcode = a.start;
    test.pcode_size = a.update;
    y.rcode = b.start;
    y.rcode_size = b.bytes;
  }
  void measure() {
    auto start = tick();
    for (size_t i = 0; i < bits.size(); ++i) {
      predictions[i] = test.predict();
      test.update(bits[i]);
    }
    hot = tick() - start;
  }
  void verify() {
    for (size_t i = 0; i < bits.size(); ++i) {
      int p = ref.predict0();
      compare(p, predictions[i], "cache probability");
      checksum += p;
      ref.update0(bits[i]);
    }
    sameModel(ref, test, 3);
    sameVM(x, y);
  }
};
static void concurrent(int n, bool distinct, int run = 0, size_t count = 32768) {
  const auto s0 = jit::codeCache().snapshot();
  std::vector<std::unique_ptr<Worker>> w;
  for (int i = 0; i < n; ++i)
    w.push_back(std::make_unique<Worker>(i, distinct ? i : 0, count));
  for (auto& v : w)
    for (auto& t : w)
      if (v.get() != t.get())
        require(&v->test.comp[0].cm[0] != &t->test.comp[0].cm[0] &&
                    &v->test.comp[1].ht[0] != &t->test.comp[1].ht[0] &&
                    &v->y.h[0] != &t->y.h[0],
                "shared mutable storage");
  jit::CacheStats start;
  long long begin = 0;
  std::barrier first(n);
  std::barrier bound(n, [&]() noexcept {
    start = jit::codeCache().snapshot();
    begin = tick();
  });
  std::vector<std::thread> threads;
  for (int i = 0; i < n; ++i)
    threads.emplace_back([&, i] {
      first.arrive_and_wait();
      w[i]->bind();
      bound.arrive_and_wait();
      w[i]->measure();
    });
  for (auto& t : threads)
    t.join();
  const auto wall = tick() - begin;
  auto end = jit::codeCache().snapshot();
  std::uint64_t totalWait = 0, build = 0, install = 0, cold = 0, slowest = 0;
  for (int i = 0; i < n; ++i) {
    auto& v = *w[i];
    require(v.a && v.b, "unavailable generated code");
    v.verify();
    for (int j = 0; j < i; ++j) {
      auto& t = *w[j];
      require((t.a.start == v.a.start) == !distinct && (t.b.start == v.b.start) == !distinct,
              "wrong image identity");
    }
    totalWait += v.cm.wait + v.vm.wait;
    build += v.cm.build + v.vm.build;
    install += v.cm.install + v.vm.install;
    cold += v.first;
    slowest = std::max(slowest, std::uint64_t(v.hot));
  }
  auto misses = end.installed - s0.installed, hits = end.hits - s0.hits;
  const size_t expected = run ? 0 : 2 * size_t(distinct ? n : 1);
  require(start.lookups == end.lookups, "cache lookup in bit loop");
  require(misses == expected && hits + misses == 2 * size_t(n) && !end.failed,
          "cache concurrency");
  std::printf(
      "workers=%d distinct=%d run=%d bits=%zu hits=%zu misses=%zu duplicates=0 wait_ns=%llu "
      "compile_ns=%llu install_ns=%llu bind_ns=%llu loop_ns=%lld slowest_ns=%llu code=%zu "
      "key=%zu "
      "rss=%ld Mbit_s=%.4f OK\n",
      n, int(distinct), run, n * count, hits, misses, totalWait, build, install, cold, wall,
      slowest, end.codeBytes, end.keyBytes, rss(), double(n * count) * 1000 / wall);
}
static Bytes pressureProgram(int i, const std::string& mode) {
  Bytes bytes{135, U8(i), 135, U8(i >> 8)};
  if (mode == "bytes")
    bytes.resize(4094, 60);
  bytes.insert(bytes.end(), {56, 0});
  if (mode == "keys")
    bytes.resize(65527, 0);
  return bytes;
}
static void saturation(const std::string& mode) {
  require(!jit::arena().used() && !jit::codeCache().snapshot().lookups,
          "requires a fresh process");
  ZPAQL a, b;
  U8* first = nullptr;
  const auto reason = mode == "bytes"  ? jit::Decline::bytes
                      : mode == "keys" ? jit::Decline::keys
                                       : jit::Decline::entries;
  size_t bytes = 0;
  for (int i = 0; i <= 2048; ++i) {
    const auto code = pressureProgram(i, mode);
    program(a, code);
    program(b, code);
    b.run(i);
    a.run0(i);
    sameVM(a, b);
    if (!i)
      first = b.rcode;
    if (!b.rcode) {
      require(i > 0 && b.rcode_size == -1, "wrong binding");
      b.run(19);
      a.run0(19);
      sameVM(a, b);
      auto before = jit::codeCache().snapshot();
      jit::CacheReport report;
      require(!jit::compileVm(code, 5, 4, nullptr, false, &report) && report.reason == reason,
              "wrong limit");
      require(before.codeBytes == bytes && bytes == jit::arena().used() &&
                  before.installed == size_t(i),
              "uncommitted entry");
      if (mode == "entries")
        require(i == 2048, "entry limit");
      if (mode == "bytes")
        require(bytes > 8000000 && i < 2048, "byte limit");
      if (mode == "keys")
        require(before.keyBytes > 8000000 && i < 2048, "metadata limit");
      auto saved = pressureProgram(0, mode);
      program(a, saved);
      program(b, saved);
      b.run(241);
      a.run0(241);
      sameVM(a, b);
      require(first == b.rcode && first, "evicted live entry");
      std::printf("limit=%s entries=%d code=%zu keys=%zu reason=%s rss=%ld old image and "
                  "interpreter OK\n",
                  mode.c_str(), i, bytes, before.keyBytes, jit::describe(report.reason), rss());
      return;
    }
    bytes += (b.rcode_size + 63) & ~size_t(63);
  }
  fail("no saturation");
}
// Repeated bindings under contention, excluding setup and verifier work.
static void rebind(int workers, bool distinct) {
  constexpr int rounds = 192;
  require(workers >= 1 && workers <= 8, "worker bounds");
  std::vector<std::unique_ptr<Worker>> w;
  for (int i = 0; i < workers; ++i)
    w.push_back(std::make_unique<Worker>(i, distinct ? i : 0, 1024));
  std::vector<std::thread> threads;
  std::array<long long, 8> cold{}, elapsed{};
  std::array<unsigned, 8> hits{}, completed{};
  std::barrier start(workers);
  for (int t = 0; t < workers; ++t)
    threads.emplace_back([&, t] {
      auto& v = *w[t];
      start.arrive_and_wait();
      v.bind();
      cold[t] = v.first;
      start.arrive_and_wait();
      auto begin = tick();
      for (int i = 0; i < rounds; ++i) {
        v.bind();
        hits[t] += v.a.hit + v.b.hit;
        completed[t] += bool(v.a) + bool(v.b);
      }
      elapsed[t] = tick() - begin;
      start.arrive_and_wait();
      v.measure();
    });
  for (auto& t : threads)
    t.join();
  unsigned found = 0;
  for (int t = 0; t < workers; ++t) {
    require(completed[t] == 2 * rounds, "cache benchmark missed a native image");
    w[t]->verify();
    found += hits[t];
  }
  const unsigned entries = workers * rounds * 2;
#ifdef ZPAQ_A64_UNCACHED
  compare(found, 0u, "unexpected hit");
#else
  compare(found, entries, "expected hit");
#endif
  const auto initial = *std::max_element(cold.begin(), cold.end());
  const auto repeated = *std::max_element(elapsed.begin(), elapsed.end());
  std::printf("%d,%d,%u,%u,%lld,%lld,%zu,%ld\n", workers, int(distinct), entries, found,
              initial, repeated, jit::arena().used(), rss());
}
static void stress(int seconds) {
  require(seconds > 0 && seconds <= 3600, "stress duration");
  saturation("entries");
  const auto start = jit::codeCache().snapshot();
  auto until = Clock::now() + std::chrono::seconds(seconds);
  std::array<size_t, 8> counts{}, misses{};
  std::array<std::exception_ptr, 8> failures{};
  std::vector<std::thread> threads;
  for (size_t t = 0; t < counts.size(); ++t)
    threads.emplace_back([&, t] {
      try {
        std::mt19937 rng(101 + t);
        ZPAQL a, b;
        while (Clock::now() < until) {
          int id = int(rng() & 2047);
          const bool decline = (counts[t] % 8) == 0;
          if (decline) {
            id += 2048;
            ++misses[t];
          }
          auto code = pressureProgram(id, "entries");
          program(a, code);
          program(b, code);
          for (int j = 0; j < 128; ++j) {
            auto x = rng();
            a.run0(x);
            b.run(x);
            compare(a.a, b.a, "stress result");
          }
          sameVM(a, b);
          require(decline ? (!b.rcode && b.rcode_size == -1) : b.rcode != nullptr,
                  "stress binding");
          ++counts[t];
        }
      } catch (...) {
        failures[t] = std::current_exception();
      }
    });
  for (auto& t : threads)
    t.join();
  size_t attempts = 0, declines = 0;
  for (size_t t = 0; t < counts.size(); ++t) {
    if (failures[t])
      std::rethrow_exception(failures[t]);
    attempts += counts[t];
    declines += misses[t];
  }
  auto end = jit::codeCache().snapshot();
  require(start.installed == end.installed && start.codeBytes == end.codeBytes &&
              start.keyBytes == end.keyBytes,
          "unbounded storage");
  require(attempts == end.lookups - start.lookups && declines == end.failed - start.failed &&
              attempts - declines == end.hits - start.hits && declines > 0,
          "stress count");
  std::printf(
      "stress workers=8 seconds=%d bindings=%zu transitions=%zu hits=%zu declines=%zu code=%zu "
      "keys=%zu rss=%ld OK\n",
      seconds, attempts, 128 * attempts, attempts - declines, declines, end.codeBytes,
      end.keyBytes, rss());
}
int main(int argc, char** argv) try {
  std::string mode = argc > 1 ? argv[1] : "collision";
  if (mode == "rebind" && argc == 4)
    rebind(std::stoi(argv[2]), std::stoi(argv[3]));
  else if (mode == "stress" && argc == 3)
    stress(std::stoi(argv[2]));
  else if (mode == "collision") {
    collisions();
    modelKeys();
  } else if (mode == "workers") {
    require(argc == 4, "workers count distinct");
    require(std::stoi(argv[2]) >= 1 && std::stoi(argv[2]) <= 8, "worker bounds");
    for (int k = 0; k < 3; ++k)
      concurrent(std::stoi(argv[2]), std::stoi(argv[3]), k);
  } else if (mode == "bytes" || mode == "entries" || mode == "keys")
    saturation(mode);
  else
    fail("mode");
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
