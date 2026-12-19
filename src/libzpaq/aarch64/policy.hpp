// Cost estimates in nanoseconds. No timer, lock or adaptive counter on a bit.
#pragma once
#include "options.hpp"
#include "cache.hpp"
#include <system_error>
#ifdef ZPAQ_A64_TRACE
#include <cstdio>
#endif

namespace libzpaq::a64::policy {
enum class Unit : Word { context, post, encode, decode };
enum class Tier : Word { interpreted, direct, optimized };
using Cost = std::uint64_t;
inline constexpr Word limit = 1u << 26;
inline constexpr Word never = std::numeric_limits<Word>::max();
inline constexpr int stay = std::numeric_limits<int>::min();
inline constexpr Cost coldStart = 1140000;  // policy query and first MAP_JIT reservation
struct Effort {
  Cost compilation;
  int saving;  // conservative ns per input symbol saved against the interpreter
};
struct Estimate {
  Effort direct, optimized;
};
struct Decision {
  Tier tier = Tier::interpreted;
  Word threshold = never;
  Cost setup = 0;
  int saving = 0;
  Cost net = 0;
};

constexpr Decision choose(Word left, Estimate cost, Presence direct, Presence optimized) {
  Decision best;
  auto tryTier = [&](Tier tier, Effort e, Presence state) {
    if (state == Presence::full || e.saving <= 0) return;
    // A cache hit includes synchronization, binding and the transition.
    const Cost setup = state == Presence::hit
                           ? 500
                           : e.compilation + 600 + (state == Presence::cold ? coldStart : 0);
    const Cost need = setup / Cost(e.saving) + 1;  // equality is insufficient
    if (need >= limit) return;
    const Cost benefit = Cost(std::min(left, limit)) * Cost(e.saving);
    if (benefit > setup && benefit - setup > best.net)
      best = {tier, Word(need), setup, e.saving, benefit - setup};
    else if (best.tier == Tier::interpreted && need < best.threshold)
      best = {Tier::interpreted, Word(need), setup, e.saving, 0};
  };
  tryTier(Tier::direct, cost.direct, direct);
  tryTier(Tier::optimized, cost.optimized, optimized);
  return best;
}
// A delayed counter reaches zero on the last interpreted symbol. Its next
// use is a fresh boundary. One byte means exactly eight completed predictions.
constexpr int delay(Word symbols, Word scale = 1) {
  if (symbols == never) return stay;
  return symbols ? -1 - int(std::min(symbols, limit) * scale) : 0;
}
constexpr Estimate estimate(Unit unit, Word components, Word bytes) {
  const int n = int(std::min(components, 255u));
  const Cost p = std::min(bytes, 65535u);
  if (unit == Unit::post || unit == Unit::context) {
    int saving = 0;
    if (unit == Unit::post)
      saving = p < 6 ? 2 : p < 64 ? 18 : p < 125 ? 32 : 78;
    else
      saving = p <= 3 ? 0 : p <= 24 ? 3 : p <= 80 ? 28 : int(std::min<Cost>(p / 2, 220));
    // Short VM bodies have no measurable gain from a second pass.
    const int extra = saving > 0 && p >= 80 ? 1 : 0;
    return {{1500 + 55 * p, saving}, {3000 + 170 * p, saving + extra}};
  }
  // The codec price includes HCOMP. All figures are per completed byte.
  const bool encode = unit == Unit::encode;
  const int direct = n <= 2 ? (p <= 24 ? 31 : 70) : n < 16 ? 14 * n : 23 * n;
  const int opt = n <= 2   ? (p <= 24 ? (encode ? 67 : 76) : (encode ? 116 : 144))
                  : n < 16 ? (encode ? 24 : 23) * n
                           : (encode ? 33 : 29) * n;
  return {{3500 + 550 * Cost(n) + 55 * p, direct}, {5600 + 1150 * Cost(n) + 150 * p, opt}};
}

// A canonical lazy2 match costs more per input symbol when it expands to
// many output bytes. The hint cannot authorize reads or size allocations.
// Price at most 24 output bytes per projected symbol and cap total work.
constexpr Word lazyWork(Word count, size_t original) {
  count = std::min(count, limit);
  const auto hint = std::min<size_t>(original, 24 * count);
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_LOCAL_PC)
  // A long match has less marginal interpretation cost than several short ones.
  const auto extra = hint > count ? hint - count : 0;
  const auto shortRuns = std::min<size_t>(extra, 3 * count);
  return Word(std::min<size_t>(limit, count + shortRuns / 3 + (extra - shortRuns) / 6));
#else
  return hint <= count ? count : Word(std::min<size_t>(limit, count + (hint - count) / 4));
#endif
}

inline Presence availability(const CacheKey& key) noexcept {
#ifdef ZPAQ_A64_UNCACHED
  return Presence::cold;
#else
  try {
    auto* cache = activeCache.load(std::memory_order_acquire);
    return cache ? cache->presence(key) : Presence::cold;
  } catch (const std::system_error&) {
    return Presence::full;
  }
#endif
}

// Keep the established immediate path for families in which several
// short streams in a single process lost more than the cold call gained.
constexpr bool schedule(Unit unit, Word components, Word programBytes) {
#ifdef ZPAQ_A64_SCHEDULE_ALL
  return true;
#else
  return components <= 2 && (programBytes <= 24 || unit == Unit::decode);
#endif
}

// A short stream may recur in the same worker. Only an identical bytecode
// and the same direction can predict reuse. This tiny history never owns
// code and never authorizes memory access. Long keys use only visible work.
struct Recurrence {
  struct Sample {
    std::array<Byte, 512> bytes{};
    Word size = 0, seen = 0;
  };
  Sample recent[4]{};
  Word forecast(Unit unit, std::span<const Byte> key, Word visible) noexcept {
    if (visible < 128 || key.empty() || key.size() > 512) return visible;
    auto& s = recent[Word(unit)];
    if (s.size != key.size() || !std::equal(key.begin(), key.end(), s.bytes.begin())) {
      std::copy(key.begin(), key.end(), s.bytes.begin());
      s.size = Word(key.size());
      s.seen = 0;
    }
    s.seen = std::min(3u, s.seen + 1);
    // Count distinct observations of the same shape. A repeated recipe
    // predicts a bounded stream of similar work, never an unbounded run.
    const Word factor = s.seen == 1 ? 1 : s.seen == 2 ? 8 : 16;
    return std::min(visible, limit / factor) * factor;
  }
};
inline Word forecast(Unit unit, std::span<const Byte> code, size_t visible) {
  thread_local Recurrence history;
  return history.forecast(unit, code, Word(std::min<size_t>(visible, limit)));
}

#ifdef ZPAQ_A64_TRACE
inline void trace(Unit unit, size_t visible, Word left, Presence a, Presence b, Decision d) {
  std::fprintf(stderr, "@@tier %c %zu %u %u %u %u %u %llu %d %llu\n", "HPED"[Word(unit)], visible,
               left, Word(a), Word(b), Word(d.tier), d.threshold,
               static_cast<unsigned long long>(d.setup), d.saving,
               static_cast<unsigned long long>(d.net));
}
#endif
}  // namespace libzpaq::a64::policy
