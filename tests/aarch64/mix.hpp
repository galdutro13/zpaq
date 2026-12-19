#pragma once
#include "observe.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <map>

namespace mix_test {
using namespace observer;
namespace jit = libzpaq::a64;
using K = jit::MixKernel;
struct Variant {
  const char* name;
  K kernel;
  bool tail;
  bool cssc;
};
inline constexpr Variant variants[] = {
    {"scalar", K::scalar, false, false}, {"neon", K::neon, false, false},
    {"dual", K::dual, false, false},     {"neonTail", K::neon, true, false},
    {"dualTail", K::dual, true, false},  {"scalarCssc", K::scalar, false, true},
    {"neonCssc", K::neon, false, true},  {"dualCssc", K::dual, false, true},
    {"neonFull", K::neon, true, true},   {"dualFull", K::dual, true, true},
    {"auto", K::automatic, false, false}};
inline constexpr size_t count = std::size(variants);
inline std::string model(int width) {
  std::string m = "comp 0 0 0 0 " + std::to_string(width + 1);
  for (int i = 0; i < width; ++i)
    m += " " + std::to_string(i) + " const " + std::to_string(gen() % 256);
  return m + " " + std::to_string(width) + " mix 0 0 " + std::to_string(width) +
         " 255 255 hcomp halt end";
}
// Reuse identical test images (e.g. one and two accumulators at width four).
struct Images {
  jit::Image entry[count]{};
  explicit Images(ZPAQL& z) {
    std::map<jit::Words, jit::Image> seen;
    jit::ModelBytes code(&z.header[6], size_t(z.cend - 6));
    for (size_t i = 0; i < count; ++i) {
      auto v = variants[i];
      jit::ModelOptions opt;
      opt.mix = v.kernel;
      opt.vectorTail = v.tail;
      opt.cssc = v.cssc;
      int offset = 0;
      auto words = jit::ModelCompiler(opt).build(code, offset);
      auto [it, inserted] = seen.try_emplace(words);
      if (inserted) it->second = jit::arena().publish(words, offset);
      entry[i] = it->second;
      require(entry[i] && entry[i].update == offset, "MIX image unavailable");
      if (v.cssc && !jit::hasCssc()) {
        int plain = 0;
        opt.cssc = false;
        require(jit::ModelCompiler(opt).build(code, plain) == words && plain == offset,
                "unsupported CSSC emitted");
      }
    }
  }
  void select(Predictor& p, size_t i) const {
    p.pcode = entry[i].start;
    p.pcode_size = entry[i].update;
  }
};
}  // namespace mix_test
