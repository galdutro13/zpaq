// PCOMP must be interruptible exactly at each externally visible write.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include <algorithm>
#include <fstream>
using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static bool disabled;
static void checkMode(ZPAQL& z) {
  require(disabled ? !z.rcode && z.rcode_size == -1 : z.rcode != nullptr, "PCOMP route");
}
static void transitions() {
  location = "PCOMP LJ loop";
  Bytes pc{255, 3, 0, 223, 127, 47, 1, 56, 79, 5, 57, 1, 57, 10, 8, 223, 0, 8, 47, 246, 56, 0};
  ZPAQL a, b;
  StringBuffer out1, out2;
  program(a, pc, true);
  program(b, pc, true);
  a.output = &out1;
  b.output = &out2;
  for (int i = 0; i < 30001; ++i) {
    U32 x = i == 30000 ? ~0u : gen() & 255;
    a.run0(x);
    b.run(x);
    checkMode(b);
    sameVM(a, b);
  }
  a.flush();
  b.flush();
  require(out1.size() > 65536 && out1.size() == out2.size(), "PCOMP output length");
  compareData(out1.c_str(), out2.c_str(), out1.size(), "PCOMP bytes");
  std::printf("PCOMP transitions=30001 output=%zu bytes, multiple flushes OK\n", out1.size());
}
struct Fault {};
struct Event {
  size_t bytes, position;
  U32 curr, rpos, wpos, low, high, a, b, c, d;
  int pc, flag;
  uint64_t hashed;
  bool operator==(const Event&) const = default;
};
struct Sink final : Writer {
  Decompresser& d;
  StringBuffer& reader;
  SHA1& hash;
  int failAt;
  std::vector<Event> events;
  std::string bytes;
  Sink(Decompresser& d, StringBuffer& reader, SHA1& hash, int failAt)
      : d(d), reader(reader), hash(hash), failAt(failAt) {}
  void put(int) override { fail("unexpected put"); }
  void write(const char* p, int n) override {
    auto& z = d.pp.z;
    auto& dec = d.dec;
    events.push_back({size_t(n), reader.rpos, dec.curr, dec.rpos, dec.wpos, dec.low, dec.high, z.a,
                      z.b, z.c, z.d, z.pc - z.hbegin, z.f, hash.usize()});
    if (int(events.size()) == failAt) {
      bytes.append(p, n / 2);  // Partially committed external effect. No retry.
      throw Fault{};
    }
    bytes.append(p, n);
  }
};
struct Stream {
  Decompresser d;
  StringBuffer reader;
  SHA1 hash;
  Sink writer;
  Stream(StringBuffer& archive, bool oracle, int failAt) : writer(d, reader, hash, failAt) {
    reader.write(archive.c_str(), int(archive.size()));
    d.setInput(&reader);
    d.setOutput(&writer);
    d.setSHA1(&hash);
    require(d.findBlock() && d.findFilename(), "block not found");
    d.readComment();
    require(d.decompress(0) && d.pp.state == 5, "PCOMP not loaded");
    if (oracle) {
      d.pp.z.rcode_size = -1;
      d.z.rcode_size = -1;
      d.z.rcode = nullptr;
      d.dec.pr.pcode = nullptr;
      d.dec.pr.pcode_size = -1;
    }
    d.pp.z.outbuf.resize(2047);
  }
  int next(int n) {
    try {
      return d.decompress(n);
    } catch (const Fault&) {
      return -1;
    }
  }
};
static void compareSteps(StringBuffer& archive, const std::string& raw, int failAt) {
  Stream a(archive, true, failAt), b(archive, false, failAt);
  auto& x = a.d.pp.z;
  auto& y = b.d.pp.z;
  size_t observed = 0;
  int k = 0, result = 1;
  while (result == 1) {
    const int sizes[] = {1, 7, 37};
    const int n = failAt ? -1 : sizes[k++ % 3];
    result = a.next(n);
    compare(result, b.next(n), "partial read result");
    compare(a.d.state, b.d.state, "segment");
    compare(a.d.buffered(), b.d.buffered(), "read-ahead");
    compare(a.reader.rpos, b.reader.rpos, "read cursor");
    compare(a.d.dec.curr, b.d.dec.curr, "frame");
    compare(a.d.dec.low, b.d.dec.low, "low");
    compare(a.d.dec.high, b.d.dec.high, "high");
    compare(x.a, y.a, "A");
    compare(x.b, y.b, "B");
    compare(x.c, y.c, "C");
    compare(x.d, y.d, "D");
    compare(x.f, y.f, "flag");
    compare(x.pc, y.pc, "PC");
    compare(x.bufptr, y.bufptr, "pending output");
    compare(a.hash.usize(), b.hash.usize(), "hashed");
    compare(a.writer.events.size(), b.writer.events.size(), "write count");
    if (result != 1 || k % 1024 == 0 || observed != a.writer.events.size()) {
      observed = a.writer.events.size();
      sameVM(x, y);
      sameDecoder(a.d.dec, b.d.dec);
      require(a.writer.events == b.writer.events, "writer observation during OUT");
      require(a.writer.bytes == b.writer.bytes, "writer effect");
    }
    require(k < 100000, "partial read bound");
  }
  checkMode(y);
  require(!x.rcode, "PCOMP oracle compiled");
  compareData(a.hash.result(), b.hash.result(), 20, "output checksum");
  if (failAt) {
    require(result == -1 && int(observed) == failAt, "writer failure was swallowed or repeated");
    require(raw.starts_with(b.writer.bytes), "external partial output");
    return;
  }
  require(result == 0 && raw == b.writer.bytes, "round trip");
  char endA[21]{}, endB[21]{};
  a.d.readSegmentEnd(endA);
  b.d.readSegmentEnd(endB);
  compareData(endA, endB, 21, "archive checksum");
  SHA1 hash;
  hash.write(raw.data(), raw.size());
  require(endA[0] == 1, "checksum missing");
  compareData(hash.result(), endA + 1, 20, "checksum mismatch");
  require(!a.d.findFilename() && !b.d.findFilename(), "unexpected second segment");
  sameDecoder(a.d.dec, b.d.dec);
}
static void inventory() {
  std::ifstream file("tests/aarch64/models.txt");
  require(bool(file), "missing PCOMP inventory");
  std::vector<std::string> methods;
  std::string method;
  while (std::getline(file, method)) {
    int args[9]{};
    makeConfig(method.c_str(), args);
    if (args[1]) methods.push_back(method);
  }
  require(methods.size() == 7, "inventory count");
  for (const char* extra : {"x0,4ci1", "x0,5,4,0,3,20", "x0,6,12,0,7,21,1c0,0,511i2", "x0,7ci1"})
    methods.emplace_back(extra);
  std::string raw(70011, 0);
  for (auto& c : raw) c = char(gen());
  for (size_t i = 0; i + 21 < raw.size(); i += 57) {
    for (int j = 0; j < 2; ++j) {
      raw[i + j * 7] = char(232 + j);
      raw[i + j * 7 + 4] = char(j ? 255 : 0);
    }
    std::memcpy(raw.data() + i + 14, "1231231", 7);
  }
  for (auto& m : methods) {
    location = m;
    StringBuffer src, archive;
    src.write(raw.data(), int(raw.size()));
    compressBlock(&src, &archive, m.c_str());
    compareSteps(archive, raw, 0);
    compareSteps(archive, raw, 14);
  }
  std::printf("PCOMP inventory=7 E8E9=4 partial reads=1/7/37 writer faults=%zu checksums OK\n",
              methods.size());
}
// The boundary must not discard or duplicate effects produced while interpreting.
static void promotion() {
  location = "promotion with pending output";
  PostProcessor pp;
  pp.init(0, 0);
  // OUT; A++; OUT; HALT.
  for (int c : {1, 5, 0, 57, 1, 57, 56, 0}) pp.write(c);
  require(pp.state == 5, "loading test PCOMP");
  ZPAQL ref;
  program(ref, {57, 1, 57, 56, 0}, true, 0, 0);
  ref.outbuf.resize(8003);
  pp.z.outbuf.resize(8003);
  StringBuffer s, t;
  ref.output = &s;
  pp.z.output = &t;
  int interpreted = 0;
  for (int i = 0; i < 32768; ++i) {
    ref.run0(i & 255);
    pp.write(i & 255);
    if (pp.z.rcode_size <= 0 && pp.z.rcode_size != -1) ++interpreted;
    sameVM(ref, pp.z);
  }
  require(interpreted > 0 && interpreted < 32768, "no promotion boundary");
  ref.run0(~0u);
  ref.flush();
  pp.write(-1);
  sameVM(ref, pp.z);
  checkMode(pp.z);
  compare(s.size(), t.size(), "promotion size");
  compareData(s.c_str(), t.c_str(), s.size(), "promotion data");
  std::printf("PCOMP deferred=%d promotion with pending output OK\n", interpreted);
}
static void overlap() {
  location = "LZ77 byte, offset=3, wrap=8";
  int args[9]{};
  auto cfg = makeConfig("x0,2,4,0,3,20", args);
  ZPAQL h, p;
  Compiler c(cfg.c_str(), args, h, p, nullptr);
  Bytes code(&p.header[p.hbegin], &p.header[p.hend]);
  ZPAQL x, y;
  program(x, code, true, 0, 3);
  program(y, code, true, 0, 3);
  StringBuffer s, t;
  x.output = &s;
  y.output = &t;
  x.outbuf.resize(5);
  y.outbuf.resize(5);
  for (int ch : {2, 65, 66, 67, 127, 0, 2, 127, 0, 2, -1}) {
    x.run0(ch);
    y.run(ch);
    checkMode(y);
    sameVM(x, y);
  }
  x.flush();
  y.flush();
  compare(s.size(), size_t(137), "length");
  compare(s.size(), t.size(), "written");
  for (unsigned i = 0; i < t.size(); ++i) compare(int(t.c_str()[i]), 65 + int(i % 3), "overlap");
  if (!disabled) {
    jit::VmFrame frame{
        0, y.b, y.c, y.d, U32(y.f), 0, reinterpret_cast<U8*>(&y.outbuf[0]), U32(y.outbuf.size()),
        0};
    AbiArgs call{std::uintptr_t(&frame), std::uintptr_t(&y.m[0]), std::uintptr_t(&y.h[0]),
                 std::uintptr_t(&y.r[0])};
    std::uintptr_t rc = 1;
    require(!zpaq_test_abi(y.rcode, call.data(), &rc) && !rc, "PCOMP ABI");
  }
  ZPAQL empty;
  program(empty, {56, 0}, true);
  empty.output = &t;
  empty.run(~0u);
  empty.flush();
  checkMode(empty);
  compare(t.size(), size_t(137), "empty output");
  std::puts("PCOMP overlap/wrap=137, capacity=5, empty EOS OK");
}
int main(int argc, char** argv) {
  disabled = argc == 2 && std::string(argv[1]) == "--denied";
  transitions();
  overlap();
#if !defined(ZPAQ_A64_IMMEDIATE_P)
  promotion();
#endif
  inventory();
  std::puts(disabled ? "PCOMP forced interpreter OK" : "PCOMP native OK");
}
