// Extra checks for single-file metadata, repeated seeks and independent readers.
#include "archive/io.h"
#include <filesystem>
#include <random>
#include <string>
#include <stdexcept>
#include <unistd.h>
using namespace zpaq;
namespace fs = std::filesystem;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
static void expect(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(what);
}
struct Temporary {
  std::string path = (fs::temp_directory_path() / "zpaq-tests-XXXXXX").string();
  Temporary() { expect(mkdtemp(path.data()) != nullptr, "temporary directory"); }
  ~Temporary() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};
static unsigned checks;
static void readFile(const std::string& file, size_t size) {
  std::mt19937 rnd(715 + size);
  std::vector<char> input(size), buf(131072);
  for (auto& b : input) b = char(rnd());
  {
    FileHandle f(file.c_str(), "wb");
    expect(bool(f), "open");
    if (size) expect(fwrite(input.data(), 1, size, f.get()) == size, "write");
  }
  InputArchive a(file.c_str()), b(file.c_str());
  expect(a.tell() == 0 && b.tell() == 0, "initial position");
  for (int i = 0; i < 300; ++i) {
    auto& r = (i % 2 ? a : b);
    auto& other = (i % 2 ? b : a);
    const auto before = other.tell();
    const auto pos = i < 3 ? int64_t(size) : int64_t(rnd() % (size + 3));
    const int n = i < 10 ? i : int(rnd() % buf.size());
    if (i % 3 == 0)
      r.seek(pos, SEEK_SET);
    else if (i % 3 == 1)
      r.seek(pos - int64_t(size), SEEK_END);
    else
      r.seek(pos - r.tell(), SEEK_CUR);
    expect(r.tell() == pos, "seek");
    const auto left = pos > int64_t(size) ? 0 : size - size_t(pos);
    const int expected = int(std::min(size_t(n), left));
    buf[n] = 42;
    expect(r.read(buf.data(), n) == expected, "read length");
    expect(r.tell() == pos + expected && other.tell() == before, "independent cursor");
    expect(!expected || !memcmp(&input[size_t(pos)], buf.data(), expected), "byte range");
    expect(buf[n] == 42, "overrun");
    ++checks;
  }
  // Delay this reader's first SEEK_END until the file has already grown.
  InputArchive untouched(file.c_str());
  {
    FileHandle append(file.c_str(), "ab");
    expect(bool(append) && fputc(22, append.get()) == 22, "append");
  }
  // SEEK_END stays relative to the length captured at open.
  a.seek(0, SEEK_END);
  expect(a.tell() == int64_t(size), "captured length");
  untouched.seek(0, SEEK_END);
  expect(untouched.tell() == int64_t(size), "captured length without prior seeks");
  InputArchive newer(file.c_str());
  newer.seek(-1, SEEK_END);
  expect(newer.tell() == int64_t(size) && newer.read(buf.data(), 2) == 1 && buf[0] == 22,
         "new reader");
}
int main() try {
  Temporary dir;
  for (size_t n :
       {0, 1, 2, 128, 257, 4095, 4096, 16383, 16384, 16385, 65535, 65536, 65537, 1048577})
    readFile(dir.path + "/input", n);
  InputArchive empty("/dev/null");
  char byte = 0;
  expect(empty.isopen() && empty.read(&byte, 1) == 0, "non-regular input");
  std::printf("%u seeks, partial reads, EOF, independent cursors and changed lengths OK\n", checks);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
