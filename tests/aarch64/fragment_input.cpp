// The window must preserve every cut, byte, hit and order-1 context,
// including an empty tail when a fragment ends exactly at EOF.
#include "archive/fragment_input.h"
#include <array>
#include <memory>
#include <random>
#include <stdexcept>
#include <vector>
namespace fs = zpaq::fragment_scan;
void libzpaq::error(const char* msg) { throw std::runtime_error(msg); }
static size_t fragments, files;
static void check(fs::Input& input, std::span<const fs::Byte> data,
                  unsigned maximum, unsigned minimum, unsigned threshold) {
  std::unique_ptr<FILE, decltype(&std::fclose)> file(std::tmpfile(), &std::fclose);
  if (!file || (!data.empty() &&
      std::fwrite(data.data(), 1, data.size(), file.get()) != data.size()))
    throw std::runtime_error("test file");
  std::rewind(file.get());
  input.reset();
  size_t pos = 0;
  for (;;) {
    fs::Table o1{}, expected{};
    unsigned hits = 0, matches = 0, h = 0, last = 0;
    bool eof = false;
    const auto bytes = input.next(file.get(), minimum, threshold, hits, o1, eof);
    const auto start = pos;
    bool done = true;
    while (pos < data.size()) {
      const unsigned c = data[pos++];
      const bool hit = expected[last] == c;
      matches += hit;
      h = (h + c + 1) * fs::multiple(hit);
      expected[last] = c;
      last = c;
      if (pos - start == maximum || (pos - start >= minimum && h < threshold)) {
        done = false;
        break;
      }
    }
    if (eof != done || bytes.size() != pos - start || hits != matches ||
        std::memcmp(expected, o1, sizeof(o1)) ||
        (bytes.size() && std::memcmp(bytes.data(), data.data() + start, bytes.size())))
      throw std::runtime_error("fragment input mismatch");
    ++fragments;
    if (eof) break;
  }
  ++files;
}
int main() try {
  std::mt19937 gen(317);
  std::vector<fs::Byte> data(2 * 1024 * 1024 + 13);
  for (auto& c : data) c = gen();
  for (unsigned maximum : {8128u, 65536u, 520192u, 1044468u}) {
    fs::Input input(maximum);
    for (unsigned n : {0u, 1u, maximum - 1, maximum, maximum + 1, 2 * maximum,
                       262144u, 1048576u, unsigned(data.size())}) {
      for (auto threshold : {0u, 65536u, 1u << 22})
        check(input, std::span(data).first(n), maximum, maximum / 127, threshold);
    }
  }
  std::printf("fragment windows files=%zu fragments=%zu OK\n", files, fragments);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
