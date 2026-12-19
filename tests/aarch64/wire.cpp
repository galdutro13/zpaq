// Build against the *historical* libzpaq.h + libzpaq.cpp only. Print one
// payload per segment with the consumed offset and the stored checksum.
#include "libzpaq.h"
#include <fstream>
#include <stdexcept>
#include <string>
#include <cstdio>
#include <cstring>
void libzpaq::error(const char* e) {
  throw std::runtime_error(e);
}
static void emit(const char* p, size_t n) {
  if (n && std::fwrite(p, 1, n, stdout) != n) throw std::runtime_error("dump");
}
static void number(size_t n) {
  if (n > 0xffffffffu) throw std::runtime_error("size");
  for (unsigned j = 0; j < 4; ++j) std::putchar((n >> (8 * j)) & 255);
}
int main(int argc, char** argv) try {
  using namespace libzpaq;
  if (argc != 2) throw std::runtime_error("input");
  std::ifstream f(argv[1], std::ios::binary | std::ios::ate);
  if (!f || f.tellg() < 0 || f.tellg() > (1 << 28)) throw std::runtime_error("size");
  std::string file(f.tellg(), '\0');
  if (!f.seekg(0).read(&file[0], file.size())) throw std::runtime_error("input");
  StringBuffer input;
  input.write(file.data(), int(file.size()));
  Decompresser d;
  d.setInput(&input);
  while (d.findBlock()) {
    while (true) {
      StringBuffer name, comment, out;
      if (!d.findFilename(&name)) break;
      d.readComment(&comment);
      out.setLimit(1 << 28);
      d.setOutput(&out);
      SHA1 digest;
      d.setSHA1(&digest);
      while (d.decompress(65521)) {
      }
      char check[21] = {};
      d.readSegmentEnd(check);
      if (check[0] && std::memcmp(check + 1, digest.result(), 20))
        throw std::runtime_error("checksum");
      number(file.size() - input.remaining() - d.buffered());
      number(name.size());
      number(comment.size());
      number(out.size());
      emit(check, 21);
      emit(name.c_str(), name.size());
      emit(comment.c_str(), comment.size());
      emit(out.c_str(), out.size());
      d.setOutput(nullptr);
      d.setSHA1(nullptr);
    }
  }
  return std::fflush(stdout) != 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
