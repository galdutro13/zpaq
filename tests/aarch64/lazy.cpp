// Compare at every suspension, before returning control to a Writer.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include "libzpaq/aarch64/policy.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <sys/mman.h>
#include <unistd.h>
using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}

struct Full final : Writer {
  struct Pause {};
  void put(int) override { fail("unexpected put"); }
  void write(const char*, int) override { throw Pause{}; }
};
static Bytes processor(const char* method) {
  ZPAQL h, p;
  int args[9]{};
  std::string config = makeConfig(method, args);
  Compiler compiler(config.c_str(), args, h, p, nullptr);
  return {&p.header[p.hbegin], &p.header[p.hend]};
}
static void selection(const Bytes& code) {
  require(jit::LazyCompiler::matches(code), "canonical lazy2");
  require(processor("x0,1,4,0,7,21,1") == code, "level 2");
  require(processor("x4,1,4,0,7,21,1") == code, "last rb=0");
  require(!jit::LazyCompiler::matches(processor("x5,1,5,0,3,20")), "rb != 0");
  require(!jit::LazyCompiler::matches(processor("x0,5,5,0,3,20")), "E8E9");
  auto other = code;
  for (size_t i = 0; i < code.size(); ++i) {
    other[i] ^= 1;
    require(!jit::LazyCompiler::matches(other), "single-byte mutation");
    other[i] ^= 1;
  }
  other.push_back(0);
  require(!jit::LazyCompiler::matches(other), "longer program");
  other.resize(code.size() - 1);
  require(!jit::LazyCompiler::matches(other), "truncation");
}
static size_t stops, matches, literals, entries, sequences;
struct Pair {
  ZPAQL ref, z;
  Full sink;
  Pair(const Bytes& code, unsigned mb, unsigned capacity) {
    program(ref, code, true, 0, mb);
    program(z, code, true, 0, mb);
    ref.outbuf.resize(capacity);
    z.outbuf.resize(capacity);
    ref.output = &sink;
    z.bindVm(-2);
    require(z.rcode != nullptr, "native specialization");
    const auto words = jit::LazyCompiler(mb).compile();
    require(z.rcode_size == int(4 * words.size()) &&
                !std::memcmp(z.rcode, words.data(), 4 * words.size()),
            "selected image");
  }
  void test(U32 first, const U8* rest = nullptr, U32 n = 0) {
    ++sequences;
    jit::VmFrame frame{first,
                       z.b,
                       z.c,
                       z.d,
                       U32(z.f),
                       U32(z.bufptr),
                       reinterpret_cast<U8*>(&z.outbuf[0]),
                       U32(z.outbuf.isize()),
                       0,
                       rest,
                       n};
    AbiArgs args{uintptr_t(&frame), uintptr_t(&z.m[0]), uintptr_t(&z.h[0]), uintptr_t(&z.r[0])};
    uintptr_t offset = 0;
    ref.a = first;
    ref.pc = ref.hbegin;
    auto* cursor = rest;
    int budget = 8000000;
    do {
      bool flush = false;
      try {
        for (;;) {
          require(--budget > 0, "step budget");
          if (ref.execute()) continue;
          if (!n) break;
          ref.a = *cursor++;
          ref.pc = ref.hbegin;
          --n;
        }
      } catch (Full::Pause&) {
        flush = true;
      }
      ++entries;
      require(!zpaq_test_abi(z.rcode + offset * 4, args.data(), &offset), "lazy2 ABI");
      require(offset < uintptr_t(z.rcode_size / 4) && (offset != 0) == flush, "resume address");
      require(n == frame.remaining && frame.next == cursor, "symbol cursor");
      z.a = frame.a;
      z.b = frame.b;
      z.c = frame.c;
      z.d = frame.d;
      z.f = int(frame.f);
      z.bufptr = int(frame.pos);
      z.pc = z.hbegin + int(frame.pc);
      sameVM(ref, z);
      if (flush) {
        ++stops;
        matches += frame.pc == 193;
        literals += frame.pc == 276;
        require(frame.pos == frame.capacity && (frame.pc == 193 || frame.pc == 276), "OUT");
        frame.pos = ref.bufptr = z.bufptr = 0;
      }
    } while (offset);
  }
};
static void states(const Bytes& code) {
  // Independent VM states include ring and unsigned register wraparound,
  // a zero copy length, invalid grammar, offsets past the initialized prefix.
  for (unsigned mb : {0u, 2u, 4u, 5u, 7u, 9u, 11u})
    for (unsigned size : {1u, 5u, 16u, 17u, 33u, 257u}) {
      Pair pair(code, mb, size);
      auto& x = pair.ref;
      auto& y = pair.z;
      for (size_t i = 0; i < x.m.size(); ++i) x.m[i] = y.m[i] = U8(gen());
      for (size_t i = 0; i < x.r.size(); ++i) x.r[i] = y.r[i] = gen();
      for (unsigned k = 0; k < 512; ++k) {
        location = std::to_string(mb) + "/" + std::to_string(size) + "/" + std::to_string(k);
        x.b = y.b = gen();
        x.c = y.c = gen();
        x.d = y.d = (k % 4 == 0 ? gen() : gen() % 16);
        x.r[1] = y.r[1] = (k % 8 < 5 ? k % 8 : k % 8 == 7 ? gen() : 2);
        if (x.r[1] <= 1) x.d = y.d = gen() % 4;
        x.r[2] = y.r[2] = x.r[1] == 1 ? gen() % 3 : gen() % 86;
        x.r[3] = y.r[3] = k % 3 == 0 ? gen() : gen() % 12;
        x.r[4] = y.r[4] = k % 3 == 1 ? ~U32(gen() % 16) : gen();
        pair.test(k % 29 == 0 ? gen() : gen() & 255);
      }
    }
}
// Keep the ring, output and input just inside protected pages. A single
// vector load of an out-of-range source must fault in these cases.
struct Guard {
  size_t size;
  U8* base = nullptr;
  explicit Guard(size_t bytes) {
    const auto page = size_t(sysconf(_SC_PAGESIZE));
    require(page >= 4096 && (page & (page - 1)) == 0, "page size");
    size = std::max(page, bytes);
    base =
        static_cast<U8*>(mmap(nullptr, size + 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0));
    require(base != MAP_FAILED, "mapping");
    require(!mprotect(base + page, size, PROT_READ | PROT_WRITE), "guard");
    base += page;
  }
  ~Guard() {
    const auto page = size_t(sysconf(_SC_PAGESIZE));
    munmap(base - page, size + 2 * page);
  }
  U8* addr(size_t bytes, bool right) { return base + (right ? size - bytes : 0); }
};
template <typename T>
struct Loan {
  Array<T>& a;
  T* original;
  Loan(Array<T>& a, Guard& guard, bool right) : a(a), original(a.data) {
    a.data = reinterpret_cast<T*>(guard.addr(a.size(), right));
    std::memcpy(a.data, original, a.size());
  }
  ~Loan() { a.data = original; }
};
static void edges(const Bytes& code) {
  const auto start = sequences;
  Guard in(256), out(512);
  for (auto mb : {4u, 5u, 8u, 12u, 16u, 20u}) {
    Guard memory(1u << mb);
    for (auto cap : {16u, 17u, 31u, 32u, 33u, 64u, 129u}) {
      for (auto right : {false, true}) {
        if (mb >= 16 && cap != 33) continue;
        Pair pair(code, mb, cap);
        auto& x = pair.ref;
        auto& y = pair.z;
        Loan<U8> ring(y.m, memory, right);
        Loan<char> pending(y.outbuf, out, right);
        for (size_t i = 0; i < x.m.size(); ++i) x.m[i] = y.m[i] = U8(i * 79 + (i >> 8));
        for (U32 distance : {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 127, 255, 256, 257}) {
          const U32 b = std::bit_width(distance) - 1;
          for (U32 pos : {0u, 15u, 16u, 32u, ~15u, ~14u, (1u << mb) - 1, (1u << mb) - 16}) {
            if (mb >= 16 && (distance != 16 && distance != 17)) continue;
            location = std::to_string(mb) + "/" + std::to_string(cap) + "/match@" +
                       std::to_string(pos) + " back=" + std::to_string(distance);
            x.r[1] = y.r[1] = 2;
            x.r[2] = y.r[2] = 65;
            x.r[3] = y.r[3] = b;
            x.r[4] = y.r[4] = pos;
            x.d = y.d = b;
            x.c = y.c = distance - (1u << b);
            pair.test(255);
          }
        }
        for (unsigned carry = 0; carry < 8; ++carry) {
          if (mb >= 16 && carry != 0 && carry != 7) continue;
          for (U32 len : {15, 16, 17, 18, 31, 32, 33, 34, 66}) {
            location = std::to_string(mb) + "/" + std::to_string(cap) + "/literal/" +
                       std::to_string(len) + " bits=" + std::to_string(carry);
            U8* data = in.addr(len, right);
            for (U32 i = 0; i < len; ++i) data[i] = U8(i * 177 + 93);
            x.c = y.c = (1u << carry) - 1;
            x.d = y.d = carry;
            x.r[1] = y.r[1] = 4;
            x.r[2] = y.r[2] = len;
            x.r[4] = y.r[4] = right ? ~16u : ~15u;
            pair.test(data[0], data + 1, len - 1);
          }
        }
        if (mb == 12 && cap == 129) {
          location = "length=65535, offset bits=31";
          x.r[1] = y.r[1] = 2;
          x.r[2] = y.r[2] = 65535;
          x.r[3] = y.r[3] = 31;
          x.r[4] = y.r[4] = ~16u;
          x.d = y.d = 31;
          x.c = y.c = 0;
          pair.test(255);
        }
      }
    }
  }
  std::printf("guarded literal and match calls=%zu OK\n", sequences - start);
}

static void streams(const Bytes& code) {
  for (const char* method : {"x0,1,4,0,7,21,1", "x0,1,5,0,3,20"}) {
    StringBuffer raw, archive;
    for (int i = 0; i < 32768; ++i)
      raw.put(i % 255 < 70 ? (gen() & 255) : (i / 353 + i % 19) & 255);
    compressBlock(&raw, &archive, method);
    Decompresser d;
    d.setInput(&archive);
    require(d.findBlock() && d.findFilename(), "block");
    d.readComment();
    require(d.decompress(0), "PCOMP");
    Bytes stream;
    for (int c; (c = d.dec.decompress()) != -1;) stream.push_back(U8(c));
    require(stream.size() > 4096, "short stream");
    for (unsigned count : {1u, 9u, 127u, 1024u, 65536u}) {
      location = std::string(method) + " batch=" + std::to_string(count);
      Pair pair(code, 10, count == 65536 ? 1 : 63);
      for (size_t i = 0; i < stream.size(); i += count)
        pair.test(stream[i], stream.data() + i + 1,
                  U32(std::min<size_t>(count, stream.size() - i) - 1));
      pair.test(~U32(0));
    }
  }
}
// Exercise actual control transfer from a suspended JIT to the C++ Writer.
// A failed write must leave the input cursor and the checksum unadvanced
// beyond the same points reached by the single-symbol interpreter.
struct FailingSink final : Writer {
  StringBuffer bytes;
  int calls = 0, failAt;
  explicit FailingSink(int failAt) : failAt(failAt) {}
  void put(int) override { fail("unexpected put"); }
  void write(const char* p, int n) override {
    if (++calls == failAt) throw Full::Pause{};
    bytes.write(p, n);
  }
};
struct ReaderState {
  StringBuffer data;
  FailingSink output;
  SHA1 sum;
  Decompresser decoder;
  ReaderState(const StringBuffer& archive, int failAt, bool native, bool delayed=false) : output(failAt) {
    data.write(archive.c_str(), int(archive.size()));
    decoder.setInput(&data);
    decoder.setOutput(&output);
    decoder.setSHA1(&sum);
    require(decoder.findBlock() && decoder.findFilename(), "block");
    decoder.readComment();
    require(decoder.decompress(0), "PCOMP");
    auto& vm = decoder.pp.z;
    vm.outbuf.resize(1031);
    if (native) {
      vm.bindVm(-2);
      require(vm.rcode, "PCOMP binding");
    } else
      vm.rcode_size = delayed ? jit::policy::stay : -1;
  }
  bool run() {
    try {
      require(!decoder.decompress(), "whole stream");
      return false;
    } catch (const Full::Pause&) {
      return true;
    }
  }
};
static void failures(bool delayed=false) {
  int count = 0;
  for (bool random : {false, true}) {
    StringBuffer raw, archive;
    for (unsigned i = 0; i < 24576; ++i) raw.put(random || i < 1024 ? (gen() & 255) : U8(i % 37));
    compressBlock(&raw, &archive, "x0,1,5,0,3,20");
    for (int failAt = 1; failAt <= 25; ++failAt) {
      location = std::string(random ? "random" : "periodic") + " fail=" + std::to_string(failAt);
      ReaderState a(archive, failAt, false), b(archive, failAt, !delayed, delayed);
      bool failed = a.run();
      compare(failed, b.run(), "propagated exception");
      compare(failed, failAt <= 24, "write attempt");
      compare(a.data.rpos, b.data.rpos, "reader offset");
      compare(a.output.calls, b.output.calls, "writes");
      compare(a.output.bytes.size(), b.output.bytes.size(), "bytes written");
      compareData(a.output.bytes.c_str(), b.output.bytes.c_str(), a.output.bytes.size(), "data");
      compare(a.output.bytes.size(), size_t(a.sum.usize()), "verified bytes");
      compare(a.sum.usize(), b.sum.usize(), "digest cursor");
      compareData(a.sum.result(), b.sum.result(), 20, "partial checksum");
      sameDecoder(a.decoder.dec, b.decoder.dec);
      sameVM(a.decoder.pp.z, b.decoder.pp.z);
      if (failed) ++count;
    }
  }
  std::printf("failed flushes with cursor and digest=%d OK\n", count);
}

// Comments have no authority over decompression. Vary the length hint on
// the same segment. The reference consumes the PCOMP header in advance so
// that its decision can be pinned to the interpreter before the first byte.
struct Stream {
  StringBuffer data, output;
  Decompresser d;
  SHA1 sha;
  explicit Stream(const std::string& file) {
    data.write(file.data(), int(file.size()));
    d.setInput(&data);
    d.setOutput(&output);
    d.setSHA1(&sha);
    require(d.findBlock() && d.findFilename(), "archive");
    d.readComment();
  }
};
static void comments() {
  StringBuffer input, file;
  std::string original;
  for (int i = 0; i < 98317; ++i) original.push_back(char(i % 256 < 67 ? gen() & 255 : i % 23));
  input.write(original.data(), int(original.size()));
  compressBlock(&input, &file, "x0,1,5,0,3,20", "item", "mark", true);
  std::string bytes(file.c_str(), file.size()), marker = "98317 mark";
  const auto at = bytes.find(marker);
  require(at != std::string::npos, "size field");
  unsigned calls = 0;
  for (const auto& hint :
       std::vector<std::string>{"", "0", "1", "98317 mark", "99999999", "1073741824 test", "-1",
                                "123x", "7 " + std::string(511, 'a')}) {
    auto updated = bytes;
    updated.replace(at, marker.size(), hint);
    for (int first : {0, 1, 127, 128, 16384, 32768, -1}) {
      location = "comment " + std::to_string(hint.size()) + " n=" + std::to_string(first);
      Stream a(updated), b(updated);
      require(a.d.decompress(0), "program header");
      a.d.pp.z.rcode_size = -1;
      for (int n : {first, 1023, 16384, -1}) {
        ++calls;
        bool more = a.d.decompress(n);
        compare(more, b.d.decompress(n), "partial result");
        compare(a.data.rpos, b.data.rpos, "source position");
        compare(a.output.size(), b.output.size(), "destination position");
        compareData(a.output.c_str(), b.output.c_str(), a.output.size(), "decoded");
        compare(a.sha.usize(), b.sha.usize(), "digested");
        sameDecoder(a.d.dec, b.d.dec);
        sameVM(a.d.pp.z, b.d.pp.z);
        if (!more) break;
      }
      char x[21], y[21];
      a.d.readSegmentEnd(x);
      b.d.readSegmentEnd(y);
      require(x[0] == 1 && y[0] == 1, "segment integrity");
      compareData(x, y, 21, "trailer");
      compareData(b.sha.result(), y + 1, 20, "digest");
      compare(b.output.size(), original.size(), "full size");
      compareData(original.data(), b.output.c_str(), original.size(), "full data");
    }
  }
  std::printf("nine PCOMP comments x seven request sizes, %u partial transitions OK\n", calls);
}

int main() try {
  const auto code = processor("x0,1,5,0,3,20");
  selection(code);
  states(code);
  streams(code);
  edges(code);
  failures();
#if defined(ZPAQ_NATIVE_A64) && ZPAQ_A64_POLICY == 3
  failures(true);
#endif
  comments();
  require(matches && literals && stops == matches + literals, "missing OUT type");
  std::printf("lazy2 signature=%zu calls=%zu ABI=%zu match OUT=%zu literal OUT=%zu OK\n",
              code.size(), sequences, entries, matches, literals);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
