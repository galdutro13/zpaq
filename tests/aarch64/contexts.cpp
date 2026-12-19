// Diagnostic microbenchmark for HCOMP only. Use the whole-operation
// campaign for acceptance. Run from the repository root.
#include "observe.hpp"
#include <chrono>
#include <fstream>
#include <sys/resource.h>

using namespace observer;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* e) {
  throw std::runtime_error(e);
}

static auto ticks() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}

int main() try {
  std::ifstream methods("tests/aarch64/models.txt");
  require(bool(methods), "no model inventory");
  std::string method;
  std::vector<U8> data(32768);
  for (auto& byte : data) byte = U8(gen());
  std::puts("model,series,pair,role,slot,route,bytes,code_bytes,first_ns,loop_ns,rss");
  int id = 0;
  while (std::getline(methods, method)) {
    int args[9]{};
    auto config = makeConfig(method.c_str(), args);
    ZPAQL a, b, p, q;
    Compiler c(config.c_str(), args, a, p, nullptr), d(config.c_str(), args, b, q, nullptr);
    if (!a.header[6]) continue;
    ++id;
    location = method;
    for (int series = 0; series < 3; ++series)
      for (int pair = 0; pair <= 21; ++pair) {
        for (int slot = 0; slot < 2; ++slot) {
          bool right = (pair % 2 == slot);
          auto& z = right ? b : a;
          z.inith();
          bool compiled = right && series != 0;
          const auto start = ticks();
          if (compiled)
            z.run(29);
          else
            z.run0(29);
          const auto ready = ticks();
          if (compiled)
            for (U8 x : data) z.run(x);
          else
            for (U8 x : data) z.run0(x);
          const auto done = ticks();
          require((z.rcode != nullptr) == compiled, "unexpected context route");
          rusage usage{};
          getrusage(RUSAGE_SELF, &usage);
          std::printf("%d,%d,%d,%c,%d,%s,%zu,%d,%lld,%lld,%ld\n", id, series, pair,
                      right ? 'B' : 'A', slot, compiled ? "jit" : "interpreter", data.size(),
                      z.rcode_size, ready - start, done - ready, usage.ru_maxrss);
        }
        sameVM(a, b);
      }
    std::fflush(stdout);
  }
  require(id == 9, "missing HCOMP model");
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "ERROR %s\n", e.what());
  return 1;
}
