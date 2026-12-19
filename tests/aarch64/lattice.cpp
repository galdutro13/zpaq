// Independent check of freshly initialized and reinitialized SSE tables.
#include "observe.hpp"
#include <algorithm>
#include <string>
using namespace observer;
void libzpaq::error(const char* text) {
  throw std::runtime_error(text);
}

static uint64_t cells;
static void validate(int bits, int start, int limit) {
  ZPAQL vm, post;
  const auto config = std::string("comp 0 0 0 0 3 0 const 127 1 sse ") + std::to_string(bits) +
                      " 0 " + std::to_string(start) + " " + std::to_string(limit) +
                      " 2 sse 2 1 11 3 hcomp halt end";
  location = config;
  Compiler setup(config.c_str(), nullptr, vm, post, nullptr);
  Predictor pr(vm);
  for (int pass = 0; pass < 2; ++pass) {
    pr.init();
    for (int index : {1, 2}) {
      const auto exponent = index == 1 ? bits : 2;
      const auto n = size_t(32) << exponent;
      auto& row = pr.comp[index];
      compare(row.cm.size(), n, "size");
      compare(row.limit, size_t(4 * (index == 1 ? limit : 3)), "train limit");
      const auto value = U32(index == 1 ? start : 11);
      for (size_t i = 0; i < n; ++i) {
        const auto want = (U32(pr.squash(int(i % 32) * 64 - 992)) << 17) | value;
        if (row.cm[i] != want) {
          location += " index=" + std::to_string(index) + " cell=" + std::to_string(i);
          compare(row.cm[i], want, "initial word");
        }
      }
      cells += n;
      if (pass == 0)
        std::fill_n(&row.cm[0], n, 0xdeadbeefu);
    }
  }
}
int main() try {
  for (int bits : {0, 1, 4, 5, 6, 7, 8, 10, 13, 16}) {
    validate(bits, 0, 0);
    validate(bits, 4, 1);
    validate(bits, 255, 255);
  }
  validate(19, 8, 255);
  std::printf("31 SSE configurations twice, %llu words OK\n",
              static_cast<unsigned long long>(cells));
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
