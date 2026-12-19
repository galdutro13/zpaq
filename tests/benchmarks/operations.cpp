// Isolate serialization, block setup and transforms from process and file I/O.
#include "archive/journal.h"
#include "archive/io.h"
#include "archive/selection.h"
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
  else if (operation == "seek" && argc == 3) {
    const int count = std::stoi(argv[2]);
    if (count != 1 && count != 10 && count != 100) return 2;
    const std::string pattern = "part-???.bin";
    std::string part(16384, 0);
    for (int i = 0; i < count; ++i) {
      auto path = zpaq::subpart(pattern, i + 1);
      std::FILE* f = std::fopen(path.c_str(), "wb");
      for (int j = 0; j < int(part.size()); ++j) part[j] = char(i + j);
      if (!f || std::fwrite(part.data(), 1, part.size(), f) != part.size() || std::fclose(f))
        return 3;
    }
    {
      zpaq::InputArchive reader(pattern.c_str());
      std::string bytes(4096, 0);
      const auto start = Clock::now();
      for (int i = 0; i < int(bytes.size()); ++i) {
        const int index = (i / 8 * 37) % count;
        reader.seek(index * part.size() + (i * 1297) % part.size(), SEEK_SET);
        if (reader.read(&bytes[i], 1) != 1) return 3;
      }
      elapsed = Clock::now() - start;
      for (int i = 0; i < int(bytes.size()); ++i)
        if (bytes[i] != char((i / 8 * 37) % count + (i * 1297) % part.size())) return 4;
      archive.write(bytes.data(), int(bytes.size()));
    }
    for (int i = 1; i <= count; ++i)
      if (std::remove(zpaq::subpart(pattern, i).c_str())) return 3;
  }
  else if (operation == "match" && argc == 3) {
    const std::string_view kind(argv[2]);
    zpaq::Options options;
    if (kind == "literal") options.onlyfiles.push_back("data/document-00000000.bin");
    else if (kind == "simple") options.onlyfiles.push_back("data/*.bin");
    else if (kind == "stars") options.onlyfiles.push_back("*0*0*0*0*0*0*nomatch");
    else return 2;
    std::vector<std::string> names;
    const int n = kind == "stars" ? 4096 : 150000;
    for (int i = 0; i < n; ++i) names.push_back("data/document-" + zpaq::itos(i, 8) + ".bin");
    int selected = 0;
    const auto start = Clock::now();
    for (const auto& name : names) selected += zpaq::isSelected(options, name.c_str());
    elapsed = Clock::now() - start;
    if (selected != (kind == "simple" ? n : kind == "literal" ? 1 : 0)) return 3;
    zpaq::puti<4>(archive, selected);
  }
  else if (operation == "sha1" || operation == "sha1-byte" || operation == "aes") {
    std::mt19937 random(715);
    std::string bytes(2 * 1024 * 1024 + 3, 0);
    for (auto& byte : bytes) byte = char(random() & 255);
    if (operation == "aes") {
      AES_CTR cipher(bytes.data(), 32);
      const auto start = Clock::now();
      cipher.encrypt(bytes.data() + 1, int(bytes.size()) - 1, 13);
      elapsed = Clock::now() - start;
      archive.write(bytes.data(), int(bytes.size()));
    }
    else {
      SHA1 hash;
      const auto start = Clock::now();
      if (operation == "sha1") hash.write(bytes.data() + 1, bytes.size() - 1);
      else for (size_t i = 1; i < bytes.size(); ++i) hash.put(U8(bytes[i]));
      const char* digest = hash.result();
      elapsed = Clock::now() - start;
      archive.write(digest, 20);
    }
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
