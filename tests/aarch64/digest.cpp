// Compare aligned, unaligned, and interrupted writes to the byte-at-a-time API.
// The historical and Python checks of complete segments are separate oracles.
#include "observe.hpp"
#include <array>
#include <algorithm>
using namespace observer;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
int main() try {
  std::string data(2 * 1024 * 1024 + 128, 0);
  for (auto& c : data) c = char(gen());
  SHA1 plain, blocks, split;
  int count = 0;
  std::vector<int> sizes;
  for (int i = 0; i <= 257; ++i) sizes.push_back(i);
  for (int n : {512, 4096, 16384, 65536, 131072, 262144})
    for (int t : {-1, 0, 1, 55, 63, 64, 65}) sizes.push_back(n + t);
  sizes.push_back(1 << 20);
  for (int align = 0; align < 32; ++align)
    for (int n : sizes) {
      location = "digest size=" + std::to_string(n) + " alignment=" + std::to_string(align);
      const char* src = data.data() + align;
      for (int i = 0; i < n; ++i) plain.put(static_cast<unsigned char>(src[i]));
      blocks.write(src, n);
      int i = 0;
      while (i < n) {
        int k = std::min<int>(n - i, 1 + gen() % 8192);
        if ((gen() & 15) == 0) {
          k = std::min<int>(k, 65);
          for (int j = 0; j < k; ++j) split.put(static_cast<unsigned char>(src[i + j]));
        } else
          split.write(src + i, k);
        split.write(nullptr, 0);
        i += k;
        compare(uint64_t(i), split.usize(), "length");
      }
      compare(plain.usize(), blocks.usize(), "whole length");
      auto expected = plain.result();
      compareData(expected, blocks.result(), 20, "whole");
      compareData(expected, split.result(), 20, "fragments");
      require(!plain.usize() && !blocks.usize() && !split.usize(), "reset");
      ++count;
    }
  std::printf("digest %d sizes/alignments, whole and interrupted writes, reset OK\n", count);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
