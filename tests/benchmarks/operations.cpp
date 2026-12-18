// Isolate serialization, block setup and transforms from process and file I/O.
#include "archive/journal.h"
#include <chrono>
#include <cstdio>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

void libzpaq::error(const char* message) { throw std::runtime_error(message); }

using namespace libzpaq;
using Clock = std::chrono::steady_clock;

static void fingerprint(std::string_view bytes) {
  SHA256 hash;
  for (unsigned char c : bytes) hash.put(c);
  const char* digest = hash.result();
  printf(" %zu ", bytes.size());
  for (int i = 0; i < 32; ++i) printf("%02x", unsigned(U8(digest[i])));
}

// These cases report the time inside the library. Prepare data and verify
// the encoded and restored bytes outside the interval for both directions.
int main(int argc, char** argv) {
  if (argc < 2) return 2;
  const std::string_view operation(argv[1]);
  Clock::duration elapsed{};
  StringBuffer archive;
  if (operation == "append") {
    zpaq::FileEntry entry;
    entry.date = 20200101000000LL;
    std::vector<unsigned> ids(64);
    std::iota(ids.begin(), ids.end(), 1);
    const std::string name = "dir/subdirectory/file";
    const auto start = Clock::now();
    for (int i = 0; i < 40000; ++i) {
      entry.attr = i % 2 ? 'u' + (0644 << 8) : 'w' + (1LL << 36);
      zpaq::appendEntry(archive, name, entry, ids);
    }
    elapsed = Clock::now() - start;
  }
  else if (operation == "models") {
    Compressor compressor;
    compressor.setOutput(&archive);
    const auto start = Clock::now();
    for (int i = 0; i < 6; ++i) {
      compressor.startBlock(1 + i % 3);
      compressor.startSegment();
      compressor.endSegment();
      compressor.endBlock();
    }
    elapsed = Clock::now() - start;
  }
  else {
    if (argc != 4 || (operation != "encode" && operation != "decode")) return 2;
    const std::string_view corpus(argv[3]);
    std::string data;
    std::mt19937 random(715);
    while (data.size() < 512 * 1024) {
      if (corpus == "random") data += char(random() & 255);
      else if (corpus == "repeated") data += "ZPAQ test of repeated text.\n";
      else if (corpus == "records")
        data += "id=" + std::to_string(data.size()) + " a record containing value " +
                std::to_string(random() % 10000) + "\n";
      else return 2;
    }
    data.resize(512 * 1024);
    StringBuffer input, restored;
    input.write(data.data(), int(data.size()));
    const auto start = Clock::now();
    if (std::string_view(argv[2]) == "out") {
      Compressor c;
      c.setInput(&input);
      c.setOutput(&archive);
      c.startBlock("comp 0 0 0 0 0 hcomp halt end", nullptr);
      c.startSegment();
      c.postProcess("\x39\x38", 2);  // OUT, HALT also emits the EOF byte.
      c.compress();
      c.endSegment();
      c.endBlock();
      data += char(255);
    }
    else compressBlock(&input, &archive, argv[2], "data", nullptr, false);
    const auto encoded = Clock::now();
    decompress(&archive, &restored);
    const auto decoded = Clock::now();
    elapsed = operation == "encode" ? encoded - start : decoded - encoded;
    if (std::string_view(restored.c_str(), restored.size()) != data) return 3;
    fingerprint(data);
  }
  fingerprint({archive.c_str(), archive.size()});
  printf(" %lld\n", static_cast<long long>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()));
}
