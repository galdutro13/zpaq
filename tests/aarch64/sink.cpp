// Coupled postprocessing never changes state when it declines a byte.
#include "observe.hpp"
#include "libzpaq/aarch64/modeled.hpp"
#include <array>
#include <algorithm>
using namespace observer;
using S = ModeledSink;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
static unsigned accepted = 0, slow = 0, guards = 0;
static Bytes get(const char* method) {
  ZPAQL first, post;
  int args[9]{};
  const auto source = makeConfig(method, args);
  Compiler setup(source.c_str(), args, first, post, nullptr);
  return Bytes(&post.header[post.hbegin], &post.header[post.hend]);
}
struct Both {
  ZPAQL a, b;
  bool expand;
  Both(bool length, int mb, int cap) : expand(length) {
    Bytes code = get(expand ? "x0,2,12,0,7,21,1c0,0,511i2" : "x0,3ci1");
    program(a, code, true, 9, mb);
    program(b, code, true, 9, mb);
    a.outbuf.resize(cap);
    b.outbuf.resize(cap);
    require(S::select(b) == S::general, "unbound");
    b.bindVm(-2);
    require(b.rcode != nullptr, "compile");
    bool supported = true;
#ifdef ZPAQ_A64_NO_BWT_SINK
    supported &= length;
#endif
#ifdef ZPAQ_A64_NO_LZ_SINK
    supported &= !length;
#endif
    const auto expected = supported ? (length ? S::length : S::inverse) : S::general;
    require(S::select(b) == expected, "select");
    for (int i = b.hbegin; i < b.hend; ++i) {
      b.header[i] ^= 1;
      require(S::select(b) == S::general, "mutation");
      b.header[i] ^= 1;
      ++guards;
    }
    b.hend--;
    require(S::select(b) == S::general, "truncated");
    ++b.hend;
    for (unsigned j = 0; j < b.m.size(); ++j)
      a.m[j] = b.m[j] = U8(gen());
  }
  void symbol(int k) {
    location = "length=" + std::to_string(expand) + " state=" + std::to_string(b.d) +
               " input=" + std::to_string(k);
    const bool ok = expand ? S::expand(b, k) : S::buffer(b, k);
    if (!ok) {
      sameVM(a, b);
      ++slow;
      if (!expand)
        return;
      b.run(k);
    } else
      ++accepted;
    runSteps(a, k);
    sameVM(a, b);
  }
};
// Force a short read, a write failure, a partial segment or discard after
// both programs have been loaded. Compare at the boundary of every call.
struct ShortReader : StringBuffer {
  int calls = 0, failAt = -1;
  int read(char* data, int n) override {
    if (++calls == failAt)
      libzpaq::error("reader stopped");
    return StringBuffer::read(data, std::min(67, n));
  }
};
struct Segment {
  ShortReader input;
  StringBuffer output;
  Decompresser d;
  SHA1 sum;
  Segment(StringBuffer& src, int capacity, int fault, bool bind) {
    input.write(src.c_str(), int(src.size()));
    d.setInput(&input);
    if (fault != 3)
      d.setOutput(&output);
    d.setSHA1(&sum);
    require(d.findBlock() && d.findFilename(), "segment");
    d.readComment();
    require(d.decompress(0) && d.pp.getState() == 5, "modeled PCOMP");
    auto& post = d.pp.z;
    require(!post.rcode && !post.bufptr, "unexpected byte");
    post.outbuf.resize(capacity);
    if (bind) {
      post.bindVm(-2);
      require(post.rcode != nullptr, "bound PCOMP");
    } else
      post.rcode_size = -1;
    if (fault == 1)
      input.failAt = input.calls + 3;
    if (fault == 2)
      output.setLimit(2 * capacity - 1);
  }
  std::string run(int n) {
    try {
      return d.decompress(n) ? "more" : "done";
    } catch (const std::runtime_error& ex) {
      return ex.what();
    }
  }
};
static void segments() {
  unsigned calls = 0, errors = 0, completed = 0;
  for (const char* method : {"x0,2,12,0,7,21,1c0,0,511i2", "x0,3ci1"}) {
    StringBuffer src, file;
    for (int i = 0; i < 8192; ++i)
      src.put(i % 257 < 100 ? i % 7 : U8(gen()));
    compressBlock(&src, &file, method, "t", nullptr, true);
    for (int capacity : {7, 65, 256})
      for (int fault : {0, 1, 2, 3}) {
        Segment a(file, capacity, fault, false), b(file, capacity, fault, true);
        for (int n : {0, 1, 7, 8, 31, 32, 127, 128, 511, 1024, -1}) {
          location = std::string(method) + " out=" + std::to_string(capacity) +
                     " fault=" + std::to_string(fault) + " n=" + std::to_string(n);
          auto code = a.run(n);
          compare(code, b.run(n), "status");
          compare(a.input.calls, b.input.calls, "input calls");
          compare(a.input.rpos, b.input.rpos, "input position");
          compare(a.output.size(), b.output.size(), "output size");
          compareData(a.output.c_str(), b.output.c_str(), a.output.size(), "output");
          compare(a.sum.usize(), b.sum.usize(), "hash position");
          sameDecoder(a.d.dec, b.d.dec);
          sameModel(a.d.dec.pr, b.d.dec.pr, 2);
          sameVM(a.d.z, b.d.z);
          sameVM(a.d.pp.z, b.d.pp.z);
          ++calls;
          if (code == "more")
            continue;
          if (fault == 1 || fault == 2) {
            compare(std::string(fault == 1 ? "reader stopped" : "StringBuffer overflow"), code,
                    "fault");
            ++errors;
          } else {
            compare(std::string("done"), code, "EOS");
            char end[21], other[21];
            a.d.readSegmentEnd(end);
            b.d.readSegmentEnd(other);
            require(end[0] == 1 && other[0] == 1, "checksum");
            compareData(a.sum.result(), end + 1, 20, "interpreter checksum");
            compareData(b.sum.result(), other + 1, 20, "candidate checksum");
            if (!fault)
              compare(size_t(8192), b.output.size(), "decoded bytes");
            ++completed;
          }
          break;
        }
      }
  }
  require(errors == 12 && completed == 12, "missing segment results");
  std::printf("postprocessor %u partial calls, %u failures, %u verified segments OK\n", calls,
              errors, completed);
}

int main() try {
  segments();
  for (int mb : {0, 1, 3, 4, 6, 10, 12})
    for (int cap : {1, 2, 9, 32, 64, 76, 256, 1024}) {
      Both literal(false, mb, cap), lz(true, mb, cap);
      for (int n = 0; n < 512; ++n) {
        int byte = n < 256 ? n : U8(gen());
        literal.a.b = literal.b.b = gen();
        literal.symbol(byte);
        lz.symbol(byte);
      }
      literal.symbol(-1);
      lz.symbol(-1);
      for (int i = 0; i < 256; ++i) {
        lz.a.b = lz.b.b = gen();
        lz.a.r[1] = lz.b.r[1] = 1 + gen() % 75;
        lz.a.d = lz.b.d = 2;
        const U32 offset = i % 2 ? U32(i / 2) : gen();
        lz.a.r[2] = lz.b.r[2] = offset >> 8;
        lz.symbol(U8(offset));
      }
    }
  std::printf("postprocessor %u short calls, %u slow calls, %u refusals OK\n", accepted, slow,
              guards);
} catch (const std::exception& x) {
  std::fprintf(stderr, "%s\n", x.what());
  return 1;
}
