// Process-local, immutable code. A saturated cache never recycles a live slot.
#pragma once
#include "runtime.hpp"
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <memory>
#include <span>
#include <string_view>
#include <functional>

namespace libzpaq::a64 {
enum class EntryKind : Word { context, postprocessor, predictor, encode, decode, batch };
struct Target {
  EntryKind entry = EntryKind::context;
  Word mb = 0, hb = 0, options = 0, registers = 0, fusion = 0;
  Word isa = 1;  // Base arm64 including NEON. Bit 1 enables CSSC.
  Word abi = 1, revision = 1;
  bool operator==(const Target&) const = default;
};
struct CacheKey {
  Target target;
  std::span<const Byte> program, model;
};
enum class Presence { cold, warm, hit, full };
enum class Decline { none, entries, bytes, keys, build, policy, publication };
inline const char* describe(Decline why) {
  switch (why) {
    case Decline::none:
      return "ok";
    case Decline::entries:
      return "entry-limit";
    case Decline::bytes:
      return "code-limit";
    case Decline::keys:
      return "key-limit";
    case Decline::build:
      return "compile";
    case Decline::policy:
      return "policy";
    case Decline::publication:
      return "publication";
  }
  return "unknown";
}
struct CacheReport {
  Decline reason = Decline::none;
  std::uint64_t wait = 0, build = 0, install = 0;
};
struct CacheStats {
  size_t lookups = 0, hits = 0, probes = 0, installed = 0, codeBytes = 0, keyBytes = 0, failed = 0;
};
class CodeCache {
 public:
  static constexpr size_t maxEntries = 2048, maxKeyBytes = 8u << 20;

 private:
  static constexpr size_t buckets = 2 * maxEntries;
  struct Record {
    Target target;
    std::vector<Byte> program, model;
    Image image;
    explicit Record(const CacheKey& key) : target(key.target) {
      if (!key.program.empty()) program.assign(key.program.begin(), key.program.end());
      if (!key.model.empty()) model.assign(key.model.begin(), key.model.end());
    }
    bool matches(const CacheKey& key) const {
      return target == key.target && std::ranges::equal(key.program, program) &&
             std::ranges::equal(key.model, model);
    }
  };
  mutable std::mutex gate;
  std::array<std::unique_ptr<Record>, buckets> table{};
  CacheStats stats;
  const bool collide;
  size_t index(const CacheKey& k) const {
    if (collide) return 0;
    const auto& t = k.target;
    size_t h = 0;
    auto mix = [&](size_t x) { h ^= x + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
    for (auto x :
         {Word(t.entry), t.mb, t.hb, t.options, t.registers, t.fusion, t.isa, t.abi, t.revision})
      mix(x);
    for (auto text : {k.program, k.model}) {
      mix(text.size());
      if (!text.empty())
        mix(std::hash<std::string_view>{}(
            {reinterpret_cast<const char*>(text.data()), text.size()}));
    }
    return h & (buckets - 1);
  }
  static std::uint64_t nanos() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }

 public:
  explicit CodeCache(bool forceCollisions = false) : collide(forceCollisions) {}
  CacheStats snapshot() const {
    std::lock_guard lock(gate);
    return stats;
  }
  // Advisory only. Check an exact key at stream boundaries without
  // installing an entry or touching the hit and miss counters.
  Presence presence(const CacheKey& key) const {
    std::lock_guard lock(gate);
    if (!stats.installed) return Presence::cold;
    size_t slot = index(key);
    while (table[slot]) {
      if (table[slot]->matches(key)) return Presence::hit;
      slot = (slot + 1) & (buckets - 1);
    }
    if (stats.installed >= maxEntries || stats.codeBytes >= Arena::maxBytes ||
        key.program.size() > maxKeyBytes - stats.keyBytes ||
        key.model.size() > maxKeyBytes - stats.keyBytes - key.program.size())
      return Presence::full;
    return Presence::warm;
  }
  // Compilation and installation share a single writer. Readers only enter
  // here at bind time. Once installed, an image can be called without a lock.
  template <class Builder>
  Image get(const CacheKey& key, Builder build, CacheReport* report = nullptr,
            CopyMode mode = CopyMode::complete) {
    const auto before = report ? nanos() : 0;
    const auto first = index(key);
    std::lock_guard lock(gate);
    if (report) {
      *report = {};
      report->wait = nanos() - before;
    }
    ++stats.lookups;
    size_t slot = first;
    while (table[slot]) {
      ++stats.probes;
      if (table[slot]->matches(key)) {
        ++stats.hits;
        auto hit = table[slot]->image;
        hit.hit = true;
        return hit;
      }
      slot = (slot + 1) & (buckets - 1);
    }
    ++stats.failed;  // Includes a builder or allocation throwing before publication.
    auto decline = [&](Decline reason) {
      if (report) report->reason = reason;
      return Image{};
    };
    if (report) report->reason = Decline::build;
    if (stats.installed >= maxEntries) return decline(Decline::entries);
    if (key.program.size() > maxKeyBytes - stats.keyBytes ||
        key.model.size() > maxKeyBytes - stats.keyBytes - key.program.size())
      return decline(Decline::keys);
    const auto start = report ? nanos() : 0;
    int offset = 0;
    Words words = build(offset);
    if (words.empty()) return decline(Decline::build);
    if (report) report->build = nanos() - start;
    const auto install = report ? nanos() : 0;
    // Allocate the complete key before publication. Once the executable bytes
    // are committed, only non-throwing field updates remain.
    auto record = std::make_unique<Record>(key);
    auto& executable = arena();
    if (!executable.reserved()) return decline(Decline::policy);
    auto image = executable.publish(words, offset, nullptr, mode);
    const size_t bytes = (words.size() * sizeof(Word) + 63) & ~size_t(63);
    if (!image)
      return decline(bytes > executable.reserved() - executable.used() ? Decline::bytes
                                                                       : Decline::publication);
    record->image = image;
    table[slot] = std::move(record);
    stats.keyBytes += key.program.size() + key.model.size();
    stats.codeBytes += bytes;
    ++stats.installed;
    --stats.failed;
    if (report) {
      report->reason = Decline::none;
      report->install = nanos() - install;
    }
    return image;
  }
};
// A cold scheduling probe must not construct and touch the entire hash table.
inline std::atomic<CodeCache*> activeCache{nullptr};
inline CodeCache& codeCache() {
  // Keep borrowed entry points valid during teardown of static ZPAQ clients.
  alignas(CodeCache) static std::byte storage[sizeof(CodeCache)];
  static CodeCache* const instance = [] {
    CodeCache* cache = ::new (storage) CodeCache;
    activeCache.store(cache, std::memory_order_release);
    return cache;
  }();
  return *instance;
}
template <class Builder>
inline Image bindCode(const CacheKey& key, Builder build, CacheReport* report = nullptr) {
#ifdef ZPAQ_A64_UNCACHED
  (void)key;
  if (report) *report = {};
  int update = 0;
  auto words = build(update);
  return arena().publish(words, update);
#else
  return codeCache().get(key, build, report);
#endif
}
}  // namespace libzpaq::a64
