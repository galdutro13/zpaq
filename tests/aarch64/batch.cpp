// Differential tests for the two independent stream shortcuts.
#include "observe.hpp"
#include "libzpaq/aarch64/growth.hpp"
#ifdef ZPAQ_JIT_A64
#include "abi.hpp"
#include "libzpaq/aarch64/vm.hpp"
#endif
#include <algorithm>
#include <array>
using namespace observer;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}

constexpr int frame = 65536, chunk = 16384;
static const char config[] = "comp 0 0 0 0 0 hcomp halt end";
// The subclass requires the normal Reader/Writer interface.
struct Proxy : StringBuffer {
  using StringBuffer::StringBuffer;
};
template <class F>
static std::string observe(F&& op) {
  try {
    return op() ? "more" : "end";
  } catch (const std::runtime_error& ex) {
    return ex.what();
  }
}
template <class Buffer>
struct Encoding {
  Buffer input, output;
  Compressor c;
  Encoding(const std::string& data, bool reserved, int limit, bool verify = false,
           size_t initial = 0)
      : output(initial) {
    input.write("PRE", 3);
    input.write(data.data(), int(data.size()));
    input.read(nullptr, 3);
    if (reserved) output.reserve(2 * data.size() + 512);
    c.setInput(&input);
    c.setOutput(&output);
    c.setVerify(verify);
    c.startBlock(config, nullptr);
    c.startSegment();
    if (limit >= 0) output.setLimit(output.size() + limit);
  }
};
static void checkEncoder(Encoding<Proxy>& a, Encoding<StringBuffer>& b) {
  sameEncoder(a.c.enc, b.c.enc, a.output, b.output);
  compare(a.c.state, b.c.state, "compressor state");
  compare(a.input.rpos, b.input.rpos, "source cursor");
  compare(a.output.al, b.output.al, "output capacity");
  compare(a.c.getSize(), b.c.getSize(), "verified bytes");
  if (a.c.enc.low) compareData(&a.c.enc.buf[0], &b.c.enc.buf[0], a.c.enc.low, "pending frame");
}
static void encoding(const std::string& data) {
  int failures = 0, passes = 0;
  for (bool reserved : {false, true}) {
    for (int prefix : {0, 1, chunk - 1, chunk, chunk + 1, frame - 1, frame, frame + 1}) {
      for (int limit :
           {-1, 0, 1, 2, 3, 4, frame + 3, frame + 4, frame + 5, 2 * frame + 7, 3 * frame + 12}) {
        location = "frame encoding at " + std::to_string(prefix) + "/" + std::to_string(limit);
        Encoding<Proxy> a(data, reserved, limit);
        Encoding<StringBuffer> b(data, reserved, limit);
        for (int n : {0, prefix, 2 * frame + 1, chunk, -1}) {
          auto result = observe([&] { return a.c.compress(n); });
          compare(result, observe([&] { return b.c.compress(n); }), "compress result");
          checkEncoder(a, b);
          ++passes;
          if (result == "StringBuffer overflow") {
            ++failures;
            break;
          }
          require(result == "more" || result == "end", "unexpected error");
        }
      }
    }
    Encoding<Proxy> a(data, reserved, -1, true);
    Encoding<StringBuffer> b(data, reserved, -1, true);
    for (int n : {chunk - 1, frame + 1, frame, -1}) {
      compare(a.c.compress(n), b.c.compress(n), "verify mode");
      checkEncoder(a, b);
    }
    compareData(a.c.endSegmentChecksum(), b.c.endSegmentChecksum(), 20, "verify checksum");
  }
  require(failures > 0, "no encoder failure tested");
  std::printf("frame calls=%d failures=%d pending bytes, allocation, cursors and checksums OK\n",
              passes, failures);
}

static void growing(const std::string& data) {
  for (auto initial : {129u, 307u, 4096u, 65539u}) {
    for (unsigned pos : {64, 65535, 65536, 65537, 131072, 196609}) {
      for (unsigned spare = 0; spare < 6; ++spare) {
        Encoding<Proxy> a(data, false, -1, false, initial);
        Encoding<StringBuffer> b(data, false, -1, false, initial);
        // Differing init and allocation are possible after swap().
        auto prime = [&](StringBuffer& dst) {
          StringBuffer tmp;
          tmp.reserve(pos + spare);
          auto header = dst.size();
          tmp.write(dst.c_str(), int(header));
          tmp.write(data.data(), int(pos - header));
          tmp.swap(dst);
        };
        prime(a.output);
        prime(b.output);
        compare(a.c.compress(-1), b.c.compress(-1), "complete frame compression");
        checkEncoder(a, b);
      }
    }
  }
  a64::Growth plan{0, 128};
  require(plan.through(0) && !plan.capacity, "empty plan");
  require(plan.through(128) && plan.capacity == 384, "growth at boundary");
  require(plan.through(384) && plan.capacity == 384, "exact fit");
  require(!plan.through(size_t(-1)), "allocation overflow");
  std::puts("144 frame growth and exact-fit cases checked");
}

static std::string archive(const std::string& data, bool post) {
  Proxy dst;
  Compressor c;
  c.setOutput(&dst);
  c.startBlock(config, nullptr);
  for (int n : {frame - 1, 0, frame, frame + 1, chunk - 1, chunk, chunk + 1, int(data.size())}) {
    Proxy input;
    input.write(data.data(), n);
    c.setInput(&input);
    c.startSegment();
    if (c.state == Compressor::SEG1 && post) c.postProcess("\x39\x38", 2);
    require(!c.compress(), "archive EOF");
    SHA1 sum;
    sum.write(data.data(), n);
    if (post) sum.put(255);
    c.endSegment(sum.result());
  }
  c.endBlock();
  return {dst.c_str(), dst.size()};
}
template <class Buffer>
struct Decoding {
  Buffer input, output;
  Decompresser d;
  SHA1 sum;
  Decoding(const std::string& file, int limit, bool discard) {
    input.write(file.data(), file.size());
    output.reserve(1 << 20);
    if (limit >= 0) output.setLimit(limit);
    d.setInput(&input);
    if (!discard) d.setOutput(&output);
    d.setSHA1(&sum);
    require(d.findBlock(), "missing archive");
  }
  void start() {
    require(d.findFilename(), "missing segment");
    d.readComment();
    require(d.decompress(0), "start segment");
  }
  void finish() {
    char end[21];
    d.readSegmentEnd(end);
    require(end[0] == 1, "missing checksum");
    compareData(sum.result(), end + 1, 20, "segment digest");
  }
};
static void decoding(const std::string& data) {
  int calls = 0, segments = 0, faults = 0;
  for (bool post : {false, true}) {
    const auto file = archive(data, post);
    for (int limit :
         {-2, -1, 0, chunk - 1, chunk, chunk + 1, frame - 1, frame, frame + 1, 2 * frame - 1}) {
      location = "frame decoding " + std::to_string(post) + "/" + std::to_string(limit);
      Decoding<Proxy> a(file, limit, limit == -2);
      Decoding<StringBuffer> b(file, limit, limit == -2);
      bool failed = false;
      for (int i = 0; i < 8; ++i) {
        a.start();
        b.start();
        a.d.pp.z.rcode = nullptr;
        a.d.pp.z.rcode_size = -1;
        for (int n : {1, chunk - 1, chunk + 1, frame - 1, frame, frame + 1, -1}) {
          auto result = observe([&] { return a.d.decompress(n); });
          compare(result, observe([&] { return b.d.decompress(n); }), "decompress result");
          compare(a.input.rpos, b.input.rpos, "read position");
          compare(a.output.size(), b.output.size(), "write position");
          compare(a.sum.usize(), b.sum.usize(), "bytes hashed");
          compareData(a.output.c_str(), b.output.c_str(), a.output.size(), "output");
          sameDecoder(a.d.dec, b.d.dec);
          if (post)
            sameVM(a.d.pp.z, b.d.pp.z);
          else {
            auto& x = a.d.pp.z;
            auto& y = b.d.pp.z;
            compare(x.bufptr, y.bufptr, "pending output count");
            compareData(&x.outbuf[0], &y.outbuf[0], x.bufptr, "pending output");
          }
          ++calls;
          if (result == "end") break;
          if (result == "StringBuffer overflow") {
            ++faults;
            failed = true;
            break;
          }
          require(result == "more", "unexpected decoder result");
        }
        if (failed) break;
        a.finish();
        b.finish();
        ++segments;
      }
      if (!failed) require(!a.d.findFilename() && !b.d.findFilename(), "extra segment");
    }
  }
  require(faults == 16, "decoder error coverage");
  std::printf("decoder calls=%d completed segments=%d output failures=%d checksum and discard OK\n",
              calls, segments, faults);
}

// Each read depends on the write completed before it, and the callback
// records the visible input position at that exact point.
struct Coupled : StringBuffer {
  size_t* sent = nullptr;
  std::vector<size_t> cursors;
  int read(char* p, int n) override {
    require(sent && *sent <= rpos, "advanced write");
    cursors.push_back(*sent);
    int cap = *sent ? 137 : 1;
    return StringBuffer::read(p, std::min(cap, n));
  }
};
struct Counting : StringBuffer {
  Coupled& input;
  std::vector<size_t> cursors;
  size_t sent = 0;
  Counting(Coupled& in) : input(in) { input.sent = &sent; }
  void write(const char* p, int n) override {
    require(input.rpos >= sent + size_t(n), "output cursor ahead");
    cursors.push_back(input.rpos);
    sent += n;
    StringBuffer::write(p, n);
  }
};
static void coupled(const std::string& data) {
  location = "coupled refills";
  auto file = archive(data, false);
  Coupled in;
  Counting out(in);
  in.write(file.data(), file.size());
  decompress(&in, &out);
  require(in.rpos == in.size() && in.cursors.size() > chunk && out.sent == out.size(),
          "reader/writer paths");
  require(out.cursors.front() >= chunk && out.cursors.back() == file.size(), "refill points");
  std::string expected;
  for (int n : {frame - 1, 0, frame, frame + 1, chunk - 1, chunk, chunk + 1, int(data.size())})
    expected += data.substr(0, n);
  require(out.view().size() == expected.size(), "coupled length");
  compareData(expected.data(), out.c_str(), out.size(), "coupled data");
  std::printf("coupled reads=%zu flushes=%zu OK\n", in.cursors.size(), out.cursors.size());
}

#ifdef ZPAQ_JIT_A64
namespace jit = libzpaq::a64;
static void trap() {
  location = "batch interruption at ERROR";
  for (int at : {1, 2, 31, 32, 1023, 4094}) {
    ZPAQL x, y, a, b;
    program(x, {56, 0}, true);
    program(y, {56, 0}, true);
    Decoder left(x), right(y);
    left.init();
    right.init();
    for (auto* d : {&left, &right}) {
      d->curr = d->wpos = 4096;
      std::memset(&d->buf[0], 45, d->wpos);
      d->buf[at] = 91;
    }
    for (auto* z : {&a, &b}) {
      program(*z, {223, 91, 47, 1, 0, 57, 56, 0}, true);
      z->outbuf.resize(3);
    }
    a.rcode_size = -1;
    auto code = observe([&] { return left.copyUnmodeled(a, 4096, true); });
    compare(code, observe([&] { return right.copyUnmodeled(b, 4096, true); }), "trap");
    require(code != "more" && code != "end" && right.rpos == U32(at + 1), "trap not taken");
#if ZPAQ_A64_POLICY == 0
    require(!b.rcode && b.rcode_size == -1, "interpreter policy published code");
#else
    require(b.rcode != nullptr, "missing native trap");
#endif
    sameDecoder(left, right);
    sameVM(a, b);
  }
  std::puts("six traps at interior symbols preserved preceding OUT and cursor");
}
static void abi() {
  location = "batch ABI";
  ZPAQL z;
  program(z, {57, 1, 57, 56, 0}, true);
  z.run(5);
#if ZPAQ_A64_POLICY == 0
  // The interpreter has no executable entry point to call through the ABI shim.
  require(!z.rcode && z.rcode_size == -1 && z.bufptr == 2 && z.outbuf[0] == 5 &&
              z.outbuf[1] == 6,
          "interpreter continuation");
  std::puts("interpreter PCOMP output without a native entry OK");
  return;
#endif
  std::array<U8, 4096> in{}, out{};
  for (auto& v : in) v = U8(gen());
  jit::VmFrame state{in[0], 1, 2, 3, 1, 0, out.data(), U32(out.size()), 0, in.data() + 1, 2047};
  AbiArgs call{uintptr_t(&state), uintptr_t(&z.m[0]), uintptr_t(&z.h[0]), uintptr_t(&z.r[0])};
  uintptr_t offset = 0;
  require(z.rcode && !zpaq_test_abi(z.rcode, call.data(), &offset) && offset > 0 &&
              offset < U32(z.rcode_size / 4),
          "ABI continuation");
  require(state.remaining == 0 && state.next == in.data() + 2048 && state.pos == out.size(),
          "batch cursor");
  for (unsigned i = 0; i < 2048; ++i)
    require(out[2 * i] == in[i] && out[2 * i + 1] == U8(in[i] + 1), "repeated out");
  state.pos = 0;
  require(!zpaq_test_abi(z.rcode + 4 * offset, call.data(), &offset) && !offset, "ABI final HALT");
  std::puts("ABI multi-symbol PCOMP and continuation OK");
}
#endif
int main() try {
  std::string data(4 * frame + 137, 0);
  for (auto& c : data) c = char(gen());
  encoding(data);
  growing(data);
  decoding(data);
  coupled(data);
#ifdef ZPAQ_JIT_A64
  trap();
#ifndef ZPAQ_A64_NO_BATCH
  abi();
#endif
#endif
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
