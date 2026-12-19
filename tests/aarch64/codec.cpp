// Observable exceptions, short reads, renormalization and ABI of the byte loop.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <algorithm>
#include <array>
using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static const std::string base =
    "comp 4 5 0 0 4 0 icm 2 1 isse 1 0 2 cm 3 4 3 mix 1 0 3 24 255 hcomp ";
static const std::string config = base + "c-- *c=a d=0 hash *d=a halt end";
template <class F>
static std::string caught(F f) {
  try {
    f();
    return {};
  } catch (const std::runtime_error& e) {
    return e.what();
  }
}
static void scalar(Encoder& e, int c) {
  if (c == -1) return e.encode(1, 0);
  e.encode(0, 0);
  for (int i = 7; i >= 0; --i) {
    int bit = c >> i & 1;
    e.encode(bit, e.pr.predict0() * 2 + 1);
    e.pr.update0(bit);
  }
}
static int scalar(Decoder& d) {
  if (!d.curr)
    for (int i = 0; i < 4; ++i) d.curr = d.curr << 8 | d.get();
  if (d.decode(0)) {
    if (d.curr) libzpaq::error("decoding end of stream");
    return -1;
  }
  int c = 1;
  while (c < 256) {
    int y = d.decode(d.pr.predict0() * 2 + 1);
    d.pr.update0(y);
    c = c * 2 + y;
  }
  return c - 256;
}
template <class T>
struct Pair {
  ZPAQL x, y, p, q;
  T a{x}, b{y};
  int n;
  explicit Pair(const std::string& spec = config) {
    Compiler ca(spec.c_str(), nullptr, x, p, nullptr), cb(spec.c_str(), nullptr, y, q, nullptr);
    a.init();
    b.init();
    x.rcode_size = -1;
    if (b.pr.pcode_size < -1) b.pr.pcode_size = 0;
    n = x.header[6];
  }
  void check() {
    sameModel(a.pr, b.pr, n);
    sameVM(x, y);
  }
};
struct Callback : StringBuffer {
  int failAt = -1, calls = 0;
  void put(int c) override {
    if (++calls == failAt) libzpaq::error("callback refused");
    StringBuffer::put(c);
  }
  void write(const char* buf, int n) override {
    if (++calls == failAt) libzpaq::error("callback refused");
    StringBuffer::write(buf, n);
  }
};
static void prime(StringBuffer& b) {
  b.put(0);
  b.resize(0);
}
static int attempted = 0;
static bool step(Pair<Encoder>& p, StringBuffer& s, StringBuffer& t, int value,
                 const char* message) {
  auto msg = caught([&] { scalar(p.a, value); });
  auto got = caught([&] { p.b.compress(value); });
  compare(msg, got, "exception");
  sameEncoder(p.a, p.b, s, t);
  p.check();
  if (!msg.empty()) {
    compare(msg, std::string(message), "failure type");
    ++attempted;
  }
  return msg.empty();
}
static void writers() {
  for (int n : {0, 1, 2, 3, 4, 7, 15, 16, 31, 32, 33, 63, 64, 95, 127, 256}) {
    location = "limit=" + std::to_string(n);
    Pair<Encoder> p;
    StringBuffer s, t;
    prime(s);
    prime(t);
    s.setLimit(n);
    t.setLimit(n);
    p.a.out = &s;
    p.b.out = &t;
    int i = 0;
    while (step(p, s, t, U8(gen()), "StringBuffer overflow"))
      require(++i < 600, "writer exceeded limit");
    compare(t.size(), size_t(n), "capacity");
    Pair<Encoder> custom;
    Callback x, y;
    x.failAt = y.failAt = n + 1;
    custom.a.out = &x;
    custom.b.out = &y;
    i = 0;
    while (step(custom, x, y, U8(gen()), "callback refused"))
      require(++i < 600, "expected callback");
    compare(y.calls, x.calls, "put calls");
#ifndef ZPAQ_A64_EAGER
    require((custom.b.pr.pcode_size & 3) == 0, "derived writer took a fused path");
#endif
  }
  location = "HCOMP OUT throws";
  Pair<Encoder> p(base + "out halt end");
  Callback tx, ty;
  tx.failAt = ty.failAt = 1;
  p.x.output = &tx;
  p.y.output = &ty;
  p.x.outbuf.resize(1);
  p.y.outbuf.resize(1);
  StringBuffer s, t;
  prime(s);
  prime(t);
  p.a.out = &s;
  p.b.out = &t;
  require(!step(p, s, t, 173, "callback refused"), "missing HCOMP failure");
  compare(p.b.pr.c8, 429, "last bit before HCOMP");
  std::printf("writer/limit and HCOMP failures=%d full partial state OK\n", attempted);
}
struct Source : Reader {
  Bytes raw;
  int pos = 0, step = 0, request = 0, failAt = -1;
  int get() override { return pos < int(raw.size()) ? raw[pos++] : -1; }
  int read(char* dest, int n) override {
    if (++request == failAt) libzpaq::error("reader refused");
    int size = std::min({n, int(raw.size()) - pos, step});
    if (size) std::memcpy(dest, raw.data() + pos, size);
    pos += size;
    return size;
  }
};
static Bytes stream() {
  Pair<Encoder> pair;
  StringBuffer out;
  pair.a.out = &out;
  for (int i = 0; i < 370; ++i) scalar(pair.a, U8(i * 17 + 7));
  scalar(pair.a, -1);
  for (int i = 0; i < 4; ++i) out.put(0);
  return Bytes(out.data(), out.data() + out.size());
}
static void reads() {
  const Bytes data = stream();
  int cases = 0, failures = 0, complete = 0;
  for (int size : {0, 1, 2, 3, 4, 5, 6, 7, 14, 30, 31, 32, 33, 34, 61, 97, int(data.size()) - 4,
                   int(data.size())})
    for (int chunk : {1, 2, 3, 7, 31, 32, 33, 35, 64, 65536})
      for (int failAt : {-1, 2}) {
        location = "read=" + std::to_string(size) + " chunk=" + std::to_string(chunk) +
                   " at=" + std::to_string(failAt);
        Pair<Decoder> p;
        Source x, y;
        x.raw = y.raw = Bytes(data.begin(), data.begin() + size);
        x.step = y.step = chunk;
        x.failAt = y.failAt = failAt;
        p.a.in = &x;
        p.b.in = &y;
        for (int i = 0;; ++i) {
          require(i <= 370, "end");
          int c = -2, d = -2;
          auto err = caught([&] { c = scalar(p.a); });
          compare(err, caught([&] { d = p.b.decompress(); }), "reader failure");
          compare(c, d, "symbol");
          compare(x.pos, y.pos, "source cursor");
          compare(x.request, y.request, "read calls");
          sameDecoder(p.a, p.b);
          p.check();
          if (!err.empty()) {
            ++failures;
            break;
          }
          if (d == -1) {
            require(i == 370, "premature end");
            ++complete;
            break;
          }
          // A truncated initial four-byte word incorporates the original
          // get() == -1 before the first error. Compare that behavior to
          // the scalar decoder above, not to an unavailable payload.
          if (size >= 4) compare(int(U8(i * 17 + 7)), d, "original");
        }
        ++cases;
      }
  std::printf("reader cases=%d complete=%d errors=%d cursor, state, reads OK\n", cases, complete,
              failures);
}
static void corrupt(const std::string& model = config) {
  // A zero byte follows a renormalization that made low wrap. Bit one
  // trains normally. The next prediction must precede the corruption error.
  Pair<Decoder> p(model);
  for (auto* d : {&p.a, &p.b}) {
    d->low = 0x00fffffe;
    d->high = d->curr = 0x01000000;
    d->rpos = 0;
    d->wpos = 32;
    std::memset(&d->buf[0], 0, 32);
  }
  compare(caught([&] { (void)scalar(p.a); }), std::string("archive corrupted"),
          "corruption control");
  compare(caught([&] { (void)p.b.decompress(); }), std::string("archive corrupted"), "corruption");
  sameDecoder(p.a, p.b);
  p.check();
  compare(p.a.pr.c8, 2, "first bit trained");
  compare(p.a.rpos, 4u, "four input bytes consumed");
  std::puts("four renormalizations and corruption in bit two OK");
}
static void abi(const std::string& model) {
  int entries = 0;
  for (U32 mode : {1u, 2u, 3u})
    for (U32 early : {0u, 1u, 2u, 3u}) {
      Pair<Encoder> p(model);
      jit::ModelOptions opts;
      opts.fusion = mode;
      opts.early = early;
      auto& z = p.y;
      auto image = jit::compileModel({&z.header[6], size_t(z.cend - 6)}, opts);
      require(bool(image), "ABI image");
      for (bool decoding : {false, true}) {
        if (!(mode & (decoding ? 2 : 1))) continue;
        p.b.init();
        auto& v = p.b.pr;
        std::array<U8, 34> io{};
        io.fill(170);
        jit::RangeFrame frame{v.st.ns, v.dt, 1, ~0u, decoding ? 0xaaaaaaaau : 0xf5u, nullptr};
        AbiArgs args{std::uintptr_t(v.comp),     std::uintptr_t(v.p),
                     std::uintptr_t(v.h),        std::uintptr_t(&frame),
                     std::uintptr_t(&io[1]),     std::uintptr_t(v.squasht + 2048),
                     std::uintptr_t(v.stretcht), std::uintptr_t(v.dt2k)};
        std::uintptr_t result = 0;
        int offset = decoding ? jit::decodeOffset : jit::encodeOffset;
        require(!zpaq_test_abi(image.start + offset, args.data(), &result), "byte ABI");
        require(
            result <= 255 && (decoding || result == 0xf5) && io.front() == 170 && io.back() == 170,
            "range or canary");
        require(frame.next >= &io[1] && frame.next <= &io[33], "byte bounds");
        ++entries;
      }
    }
  std::printf("fused ABI entries=%d saved registers, SP and guards OK\n", entries);
}
static void large() {
  // Choose a legal MIX model whose generic code fits but whose extension
  // exceeds the image limit. The compact code must still be usable.
  for (int n = 78; n <= 250; n += 6) {
    std::string spec = "comp 0 0 0 0 " + std::to_string(n) + " 0 const 170";
    for (int i = 1; i < n; ++i)
      spec += " " + std::to_string(i) + " mix 0 0 " + std::to_string(i) + " 24 255";
    Pair<Encoder> p(spec + " hcomp halt end");
    auto& z = p.y;
    const jit::ModelBytes model(&z.header[6], size_t(z.cend - 6));
    int offset = 0;
    auto size = jit::ModelCompiler().build(model, offset).size();
    if (size < 33000) continue;
    StringBuffer s, t;
    prime(s);
    prime(t);
    p.a.out = &s;
    p.b.out = &t;
    require(!p.b.pr.bindByte(jit::encodeByte), "unexpected extension");
    require(p.b.pr.pcode && p.b.pr.pcode_size > 0 && (p.b.pr.pcode_size & jit::noExtension),
            "lost generic image");
    const auto before = jit::codeCache().snapshot().failed;
    for (int j = 0; j < 12; ++j) require(step(p, s, t, U8(gen()), ""), "large model");
    compare(jit::codeCache().snapshot().failed, before, "repeated refused compile");
    std::printf("oversize fused model n=%d generic words=%zu retained, update offset OK\n", n,
                size);
    return;
  }
  fail("no large model");
}
int main() try {
  writers();
  reads();
  corrupt();
  corrupt("comp 0 0 0 0 2 0 icm 2 1 isse 1 0 hcomp halt end");
  abi(config);
  abi("comp 0 0 0 0 2 0 icm 2 1 isse 1 0 hcomp halt end");
  large();
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
} catch (jit::Rejection reason) {
  std::fprintf(stderr, "%s rejection=%d\n", location.c_str(), int(reason));
  return 2;
}
