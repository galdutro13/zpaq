// Direct byte timing. Diagnostic only. All model and buffer preparation
// precedes the clock. The full campaign separately includes that work.
#include "observe.hpp"
#include <array>
#include <chrono>
#include <fstream>
#include <sys/resource.h>
using namespace observer;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static auto tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
int main() try {
  std::ifstream methods("tests/aarch64/models.txt");
  std::vector<std::string> all;
  std::string line;
  while (std::getline(methods, line)) all.push_back(line);
  require(all.size() == 14, "inventory changed");
  std::puts(
      "method,round,bytes,archive,c_first_ns,c_ns_byte,c_flags,d_first_ns,d_ns_byte,d_flags,rss");
  for (int id : {9, 2, 4, 5, 6, 10}) {
    location = all.at(id - 1);
    int args[9]{};
    auto config = makeConfig(location.c_str(), args);
    ZPAQL x, y, p, q;
    Compiler ca(config.c_str(), args, x, p, nullptr), cb(config.c_str(), args, y, q, nullptr);
    Encoder e(x);
    Decoder d(y);
    Bytes data(8192), decoded(data.size());
    for (int i = 0; i <= 21; ++i) {
      for (auto& value : data) value = U8(gen());
      StringBuffer output(131072);
      output.put(0);
      output.resize(0);
      e.out = &output;
      e.init();
      if (e.pr.pcode_size < -1) e.pr.pcode_size = 0;
      auto a = tick();
      e.compress(data.front());
      auto b = tick();
      for (size_t j = 1; j < data.size(); ++j) e.compress(data[j]);
      auto c = tick();
      e.compress(-1);
      auto size = output.size();
      for (int j = 0; j < 36; ++j) output.put(0);
      d.in = &output;
      d.init();
      d.rpos = d.wpos = 0;
      if (d.pr.pcode_size < -1) d.pr.pcode_size = 0;
      auto first = tick();
      decoded[0] = U8(d.decompress());
      auto ready = tick();
      for (size_t j = 1; j < data.size(); ++j) decoded[j] = U8(d.decompress());
      auto end = tick();
      require(d.decompress() == -1 && decoded == data, "round trip");
      require(e.pr.pcode && d.pr.pcode, "interpreted COMP");
      sameVM(x, y);
      if (i == 21) sameModel(e.pr, d.pr, x.header[6]);
      rusage usage{};
      getrusage(RUSAGE_SELF, &usage);
      std::printf("%d,%d,%zu,%zu,%lld,%.4f,%d,%lld,%.4f,%d,%ld\n", id, i, data.size(), size, b - a,
                  double(c - b) / (data.size() - 1), e.pr.pcode_size & 3, ready - first,
                  double(end - ready) / (data.size() - 1), d.pr.pcode_size & 3, usage.ru_maxrss);
    }
    std::fflush(stdout);
  }
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
