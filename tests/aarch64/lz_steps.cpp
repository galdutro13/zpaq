// Test-only instrumentation, compiled against a private, marked copy of
// transforms.cpp. Binary output records exactly one semantic search result
// per consumed match or literal, followed by the delivered transform.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "libzpaq/config.h"
struct Step {
  std::uint32_t pos, start, length, prefix, literals;
  std::int32_t score;
};
static_assert(sizeof(Step) == 24);
static std::vector<Step> steps;
static void observeSearch(unsigned pos, unsigned at, unsigned len, unsigned lead, unsigned lit,
                          int score) {
  steps.push_back({pos, at, len, lead, lit, score});
}
#include "trace-transforms.inc"
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
int main(int argc, char** argv) try {
  using namespace libzpaq;
  if (argc != 4) throw std::runtime_error("method data readsize");
  std::ifstream f(argv[2], std::ios::binary | std::ios::ate);
  if (!f || f.tellg() < 0 || f.tellg() > (1 << 25)) throw std::runtime_error("data");
  std::string in(f.tellg(), '\0');
  if (!f.seekg(0).read(in.data(), in.size())) throw std::runtime_error("read");
  StringBuffer input;
  input.write(in.data(), int(in.size()));
  const int chunk = std::stoi(argv[3]);
  if (chunk <= 0 || chunk > (1 << 16)) throw std::runtime_error("chunk");
  int args[9]{};
  makeConfig(argv[1], args);
  LZBuffer lz(input, args);
  std::string out;
  char buf[65536];
  for (;;) {
    int size = lz.read(buf, chunk);
    if (size < 0 || size > chunk) throw std::runtime_error("size");
    if (!size) break;
    out.append(buf, size);
  }
  std::uint32_t n = steps.size();
  if (std::fwrite(&n, 4, 1, stdout) != 1 ||
      std::fwrite(steps.data(), sizeof(Step), n, stdout) != n ||
      std::fwrite(out.data(), 1, out.size(), stdout) != out.size())
    throw std::runtime_error("write");
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
