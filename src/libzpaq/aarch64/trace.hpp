// Per-process counters for diagnostic builds only.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdio>

namespace libzpaq::a64::trace {
using Clock = std::chrono::steady_clock;
inline long long elapsed(Clock::time_point t) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
}
struct Counts {
  using Counter = std::atomic<unsigned long long>;
  Counter one{0}, literals{0}, offsets{0};
  Counter coupled{0};
  Counter stream{0};
  Counter h{0}, p{0}, bits{0}, batched{0}, fallback{0}, fused{0};
  Counter hSlow{0}, pSlow{0}, cSlow{0}, flushes{0};
  Counter deferredH{0}, deferredP{0}, deferredC{0};
  Counter pEntries{0}, readDirect{0}, writeDirect{0}, inputBuffers{0}, outputBuffers{0};
  ~Counts() {
    std::fprintf(stderr,"@@stream %llu\n",stream.load());
    std::fprintf(stderr,"@@coupled %llu\n",coupled.load());
    std::fprintf(stderr,"@@offsets %llu\n",offsets.load());
    std::fprintf(stderr,"@@literals %llu\n",literals.load());
    std::fprintf(stderr,"@@one %llu\n",one.load());
    std::fprintf(stderr, "@@bulk %llu %llu %llu %llu %llu\n", pEntries.load(), readDirect.load(),
                 writeDirect.load(), inputBuffers.load(), outputBuffers.load());
    std::fprintf(stderr, "@@deferred %llu %llu %llu\n", deferredH.load(), deferredP.load(),
                 deferredC.load());
    std::fprintf(stderr, "@@counts %llu %llu %llu %llu %llu %llu\n", h.load(), p.load(),
                 bits.load(), batched.load(), fallback.load(), fused.load());
    std::fprintf(stderr, "@@extra %llu %llu %llu %llu\n", hSlow.load(), pSlow.load(), cSlow.load(),
                 flushes.load());
  }
};
inline Counts counts;
}  // namespace libzpaq::a64::trace
