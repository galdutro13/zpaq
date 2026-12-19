// Test-only comparison of the compiled whole-byte path and the scalar oracle.
// Compare the full observable and adaptive state *at each byte boundary*.
#include "observe.hpp"

void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
using namespace observer;

static bool padded = false;
static void exercise(int k, int count) {
  const int n = k % 4 == 0 ? 2 : k % 4 == 1 ? 10 : k % 4 == 2 ? 8 : 5;
  std::string cfg = "comp 4 8 0 0 " + std::to_string(n);
  if (n == 2) cfg += " 0 icm " + std::to_string(k % 6) + " 1 isse " + std::to_string(k % 7) + " 0";
  if (n == 10)
    cfg += " 0 const 15 1 cm " + std::to_string(k % 7) +
           " 255 "
           "2 icm " +
           std::to_string(k % 5) + " 3 isse " + std::to_string(k % 6) +
           " 2 "
           "4 match " +
           std::to_string(k % 8) + " " + std::to_string(k % 9) +
           " "
           "5 avg 4 3 " +
           std::to_string(gen() % 256) + " 6 mix2 " + std::to_string(k % 6) +
           " 1 5 255 255 "
           "7 mix 3 0 7 24 255 8 sse " +
           std::to_string(k % 5) + " 7 1 255 9 mix2 0 7 8 24 0";
  if (n == 8)
    cfg +=
        " 0 icm 4 1 isse 1 0 2 isse 3 1 3 isse 4 2 4 isse 5 3 5 isse 3 4 "
        "6 match 5 7 7 mix 6 0 7 24 255";
  if (n == 5) cfg += " 0 const 32 1 isse 2 0 2 isse 6 0 3 icm 0 4 isse 2 3";
  cfg += " hcomp c-- *c=a d=0 hash *d=a d++ hash *d=a halt end";
  location = "model=" + std::to_string(k) + " " + cfg;
  ZPAQL x, y, p, q;
  Compiler ax(cfg.c_str(), nullptr, x, p, nullptr), by(cfg.c_str(), nullptr, y, q, nullptr);
  Encoder a(x), b(y);
  StringBuffer s(padded ? 4096 : 0), t(padded ? 4096 : 0);
  if (padded) {
    s.put(0);
    t.put(0);
    s.resize(0);
    t.resize(0);
  }
  a.out = &s;
  b.out = &t;
  a.init();
  b.init();
  // Exercise the native path from byte zero. comp.cpp separately observes
  // codec policy at the actual promotion boundary.
  if (b.pr.pcode_size < -1) b.pr.pcode_size = 0;
  x.rcode_size = -1;
  std::vector<U8> data(count);
  for (int z = 0; z < count; ++z) {
    int c = data[z] = z < 64 ? (z & 1 ? 255 : 0) : z < 128 ? 170 : gen() & 255;
    location = "encode model=" + std::to_string(k) + " byte=" + std::to_string(z);
    a.encode(0, 0);
    for (int bit = 7; bit >= 0; --bit) {
      int prediction = a.pr.predict0() * 2 + 1;
      a.encode((c >> bit) & 1, prediction);
      a.pr.update0((c >> bit) & 1);
    }
    b.compress(c);
#ifdef EXPECT_COMP
    require(b.pr.pcode, "native encoder COMP");
#endif
    sameEncoder(a, b, s, t);
    sameModel(a.pr, b.pr, n);
    sameVM(x, y);
  }
  a.encode(1, 0);
  b.compress(-1);
  sameEncoder(a, b, s, t);
  for (int i = 0; i < (padded ? 36 : 4); ++i) {
    s.put(0);
    t.put(0);
  }
  require(s.size() == t.size() && !std::memcmp(s.c_str(), t.c_str(), s.size()), "encoded bytes");
  ZPAQL axd, byd, pxd, pyd;
  Compiler cx(cfg.c_str(), nullptr, axd, pxd, nullptr), cy(cfg.c_str(), nullptr, byd, pyd, nullptr);
  Decoder d(axd), e(byd);
  d.in = &s;
  e.in = &t;
  d.init();
  e.init();
  if (e.pr.pcode_size < -1) e.pr.pcode_size = 0;
  axd.rcode_size = -1;
  for (int i = 0; i < 4; ++i) d.curr = d.curr << 8 | d.get();
  for (int z = 0; z < count; ++z) {
    location = "decode model=" + std::to_string(k) + " byte=" + std::to_string(z);
    require(!d.decode(0), "premature end");
    int c = 1;
    while (c < 256) {
      const int y = d.decode(d.pr.predict0() * 2 + 1);
      d.pr.update0(y);
      c = c * 2 + y;
    }
    require(e.decompress() == c - 256 && c - 256 == data[z], "decoded byte");
#ifdef EXPECT_COMP
    require(e.pr.pcode, "native decoder COMP");
#endif
    sameDecoder(d, e);
    sameModel(d.pr, e.pr, n);
    sameVM(axd, byd);
  }
  require(d.decode(0) && e.decompress() == -1, "end of stream");
  sameDecoder(d, e);
}
int main(int argc, char** argv) try {
  padded = argc > 1 && std::string(argv[1]) == "--padded";
  if (padded) std::puts("preallocated output and padded input");
  const int models = 48, bytes = 768;
  for (int k = 0; k < models; ++k) exercise(k, bytes);
  std::printf("%d models, %d encode and %d decode byte boundaries, VM, tables, range, I/O OK\n",
              models, models * bytes, models * bytes);
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr, "ERROR: %s\n", ex.what());
  return 1;
}
