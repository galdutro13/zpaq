// Literal runs while adaptive PCOMP is still warming up.
#include "observe.hpp"
#include "libzpaq/aarch64/deferred.hpp"
#include <algorithm>
#include <array>
#include <limits>
using namespace observer;
void libzpaq::error(const char* message) {
  throw std::runtime_error(message);
}

static Bytes lazy() {
  ZPAQL h, p;
  int args[9]{};
  const auto text = makeConfig("x0,1,5,0,3,20", args);
  Compiler compile(text.c_str(), args, h, p, nullptr);
  return {&p.header[p.hbegin], &p.header[p.hend]};
}
static void runs(const Bytes& code) {
  std::array<U8, 160> buf{};
  for (auto& x : buf)
    x = U8(gen());
  unsigned batches = 0, bytes = 0, refused = 0, last = 0, compiled = 0;
  ZPAQL expected, z;
  program(z, code, true, 0, 7);
  program(expected, code, true, 0, 7);
  z.outbuf.resize(128);
  expected.outbuf.resize(128);
  for (int shift = 0; shift < 8; ++shift)
    for (int length : {1, 7, 8, 9, 15, 16, 17, 29, 64, 130})
      for (int left : {7, 8, 15, 16, 30, 128})
        for (int room : {8, 9, 15, 16, 17, 63, 128})
          for (int end : {2, 7, 8, 16, 31, 128})
            for (int budget : {0, 1, 7, 8, 17, 65535}) {
              const int n = std::min({length, left, room - 1, end, budget ? budget : 65535});
              const int delayed = budget ? -1 - budget : std::numeric_limits<int>::min();
              z.rcode_size = delayed;
              z.r[1] = expected.r[1] = 4;
              z.r[2] = expected.r[2] = length;
              z.r[4] = expected.r[4] = U32(-end);
              z.a = expected.a = gen();
              z.b = expected.b = gen();
              z.c = expected.c = gen() & ((1u << shift) - 1);
              z.d = expected.d = shift;
              z.pc = expected.pc = z.hbegin;
              z.f = expected.f = gen() & 1;
              z.bufptr = expected.bufptr = 128 - room;
              const auto* src = buf.data() + (gen() & 15);
              const int got = DeferredLiterals::take(z, src, left);
              compare(n >= 8 ? n : 0, got, "safe length");
              for (int j = 0; j < got; ++j)
                runSteps(expected, src[j]);
              const auto ready = got == budget && budget;
              compare(!budget ? delayed
                      : ready ? 0
                              : delayed + got,
                      z.rcode_size, "publication");
              sameVM(expected, z);
              if (got) {
                ++batches;
                bytes += got;
                last += got == length;
                compiled += ready;
              } else
                ++refused;
            }
  std::printf("deferred literals %u batches, %u bytes, %u limits, %u final, %u ready OK\n",
              batches, bytes, refused, last, compiled);
}
static void reject(const Bytes& code) {
  const U8 src[32]{};
  ZPAQL z;
  program(z, code, true, 0, 6);
  z.r[1] = 4;
  z.r[2] = 18;
  z.rcode_size = -128;
  auto check = [&] { require(!DeferredLiterals::take(z, src, 24), "unexpected shortcut"); };
  for (int i = z.hbegin; i < z.hend; ++i) {
    z.header[i] ^= 1;
    check();
    z.header[i] ^= 1;
  }
  --z.hend;
  check();
  ++z.hend;
  for (int i : {0, 1, 2, 3, 5, 255}) {
    z.r[1] = i;
    check();
  }
  z.r[1] = 4;
  z.d = 8;
  check();
  z.d = 33;
  check();
  for (int shift = 0; shift <= 7; ++shift) {
    z.d = shift;
    z.c = 1u << shift;
    check();
  }
  z.c = 0;
  for (int i : {0, -1, 1, 4, 128}) {
    z.rcode_size = i;
    check();
  }
  z.rcode_size = -128;
  compare(18, DeferredLiterals::take(z, src, 24), "positive control");
}
static void offsets(const Bytes& code) {
  size_t ready = 0, completed = 0, waiting = 0, refused = 0;
  ZPAQL a, b;
  for (auto bits : {0, 2, 4, 7, 10}) {
    program(a, code, true, 0, bits);
    program(b, code, true, 0, bits);
    a.outbuf.resize(256);
    b.outbuf.resize(256);
    for (size_t j = 0; j < a.m.size(); ++j)
      a.m[j] = b.m[j] = U8(gen());
    for (int budget : {0, 1, 2, 19})
      for (U32 width : {0, 1, 3, 7, 8, 9, 15, 16, 23, 24, 31, 32, 64})
        for (U32 n : {0, 1, 7, 8, 14, 15, 16, 17, 23, 24, 30, 31, 32, 33})
          for (U32 length : {0u, 1u, 2u, 7u, 8u, 17u, 33u, 127u, 255u, 256u, ~0u})
            for (int room : {1, 7, 9, 17, 54, 128, 256}) {
              const U8 byte = U8(gen());
              a.a = b.a = gen();
              a.b = b.b = gen();
              a.c = b.c = gen();
              a.d = b.d = n;
              a.f = b.f = int(gen() & 1);
              a.r[1] = b.r[1] = 2;
              a.r[2] = b.r[2] = length;
              a.r[3] = b.r[3] = width;
              a.r[4] = b.r[4] = (gen() & 1) ? ~U32(gen() % 16) : gen();
              a.bufptr = b.bufptr = 256 - room;
              a.pc = b.pc = a.hbegin;
              const int delay = budget ? -1 - budget : libzpaq::a64::policy::stay;
              b.rcode_size = delay;
              const bool allow = n < 32 && width < 32 && (width > n + 8 || length < U32(room));
              compare(allow, DeferredLiterals::offset(b, byte), "offset admission");
              if (allow) {
                runSteps(a, byte);
                if (width > n + 8)
                  ++waiting;
                else
                  ++completed;
                if (budget == 1)
                  ++ready;
              } else
                ++refused;
              compare(allow && budget ? (budget == 1 ? 0 : -budget) : delay, b.rcode_size,
                      "offset delay");
              sameVM(a, b);
            }
  }
  b.r[2] = b.r[3] = b.d = 0;
  b.r[1] = 2;
  b.bufptr = 0;
  b.rcode_size = -256;
  auto stop = [&] { require(!DeferredLiterals::offset(b, 255), "unexpected offset"); };
  for (int i = b.hbegin; i < b.hend; ++i) {
    b.header[i] ^= 1;
    stop();
    b.header[i] ^= 1;
  }
  for (auto flag : {0, 1, 3, 4, 5, 255}) {
    b.r[1] = flag;
    stop();
  }
  b.r[1] = 2;
  for (int delay : {-1, 0, 1, 128}) {
    b.rcode_size = delay;
    stop();
  }
  b.rcode_size = -2;
  require(DeferredLiterals::offset(b, 255), "offset control");
  std::printf("deferred offsets %zu complete, %zu pending, %zu guards, %zu ready OK\n",
              completed, waiting, refused, ready);
}

static void opening(const Bytes& code) {
  ZPAQL z;
  program(z, code, true, 0, 7);
  z.rcode_size = -1 - libzpaq::a64::postWarmup;
  std::array<U8, 128> data{};
  const U32 mask = 0x01555554u;
  auto test = [&](U32 word, unsigned bytes = 4) {
    std::memcpy(data.data(), &word, 4);
    return DeferredLiterals::opening(z, data.data(), bytes);
  };
  for (int i = 0; i < 4; ++i)
    require(!test(mask, i), "incomplete lookahead");
  require(test(mask), "literal continuation");
  for (unsigned j = 0; j < 32; ++j) {
    auto bit = 1u << j;
    compare((bit & (mask | 3u)) == 0, test(mask ^ bit), "prefix hint");
  }
  for (int i = z.hbegin; i < z.hend; ++i) {
    z.header[i] ^= 1;
    require(!test(mask), "altered recipe");
    z.header[i] ^= 1;
  }
  DeferredLiterals::start(z);
  require(!test(mask), "already started");
  const int credit = z.rcode_size;
  z.r[1] = 4;
  z.r[2] = 49;
  compare(49, DeferredLiterals::take(z, data.data(), 64, true), "interior literals");
  compare(credit, z.rcode_size, "discount");
  z.r[1] = 4;
  z.r[2] = 25;
  compare(25, DeferredLiterals::take(z, data.data(), 64, false), "ordinary literals");
  compare(credit + 25, z.rcode_size, "full price");
  std::printf("opening four bounds, 32 prefix bits, 302 mutations and credit OK\n");
}

static void slices(const Bytes& code) {
  ZPAQL z;
  program(z, code, true, 0, 7);
  constexpr int start = -1 - libzpaq::a64::postWarmup;
  z.rcode_size = start;
  const auto work = [&](U32 frame, U32 n, bool first) {
    return DeferredLiterals::partialWork(z, frame, n, first);
  };
  for (U32 n : {1u, 127u, 4095u, 4096u, 8192u, 16384u, 65536u, 0x7fffffffu}) {
    for (U32 frame : {0u, n - 1, n, n + 1, 2 * n, 3 * n, 4 * n, 4 * n + 1, 0xffffffffu}) {
      z.rcode_size = start;
      const size_t visible = std::min(n, frame);
      const size_t workLimit = size_t(n) * 4;
      const bool multiple = n >= 4096;
      compare<size_t>(multiple ? std::min<size_t>(frame, workLimit) : visible,
                      work(frame, n, true), "first slice");
      compare<size_t>(visible, work(frame, n, false), "first opportunity after header");
      z.rcode_size = start - 1000;
      compare<size_t>(multiple && frame <= workLimit ? 0 : visible, work(frame, n, false),
                      "pending slice");
      for (int state : {-1, 0, 32}) {
        z.rcode_size = state;
        compare<size_t>(visible, work(frame, n, true), "decided program");
      }
    }
  }
  z.rcode_size = start;
  compare<size_t>(31905, work(31905, 16384, true), "L1 initial estimate");
  compare<size_t>(32267, work(32267, 16384, true), "L2 initial estimate");
  z.rcode_size = libzpaq::a64::policy::delay(142826 - 16384);
  compare<size_t>(0, work(15521, 16384, false), "L1 final slice");
  compare<size_t>(0, work(15883, 16384, false), "L2 final slice");
  for (int i = z.hbegin; i < z.hend; ++i) {
    z.header[i] ^= 1;
    compare<size_t>(16384, work(31905, 16384, true), "different program");
    compare<size_t>(15521, work(15521, 16384, false), "different program continuation");
    z.header[i] ^= 1;
  }
  std::printf("PCOMP partial reads, bounds, 302 mutations and delayed tails OK\n");
}

// Reader, PCOMP and writer state must agree even at a partial return.
// The first member of each pair is held on the interpreter by declining
// code generation after loading just the header.
struct SliceReader {
  StringBuffer data, output;
  SHA1 sum;
  Decompresser decoder;
  explicit SliceReader(StringBuffer& archive, size_t limit, bool reference) {
    data.write(archive.c_str(), int(archive.size()));
    output.setLimit(limit);
    decoder.setInput(&data);
    decoder.setOutput(&output);
    decoder.setSHA1(&sum);
    require(decoder.findBlock() && decoder.findFilename(), "slice block");
    decoder.readComment();
    if (reference) {
      require(decoder.decompress(0), "slice header");
      decoder.pp.z.rcode_size = -1;
    }
  }
  int step(int n) {
    try {
      return int(decoder.decompress(n));
    } catch (const std::runtime_error& e) {
      require(std::string(e.what()) == "StringBuffer overflow", "unexpected slice error");
      return -1;
    }
  }
};
static void partialStream() {
  StringBuffer input, archive;
  std::mt19937 generator(7142);
  constexpr int size = 131072;
  for (int i = 0; i < size; ++i)
    input.put(i % 256 < 46 ? generator() & 255 : i % 23);
  compressBlock(&input, &archive, "x0,1,5,0,3,20", "item", nullptr, true);
  require(archive.size() > 16384 && archive.size() < 32768, "two-slice sample");
  unsigned transitions = 0, failures = 0;
  for (int first : {16384, 4095, 4096, 4097, 8192, 16383, 16385, 0, 1, 127, 128, 32768, -1})
    for (int limit : {size, size - 1, 16384, 0}) {
      location = "slice " + std::to_string(first) + " capacity " + std::to_string(limit);
      SliceReader a(archive, limit, true), b(archive, limit, false);
      int result = 1;
      for (int count : {first, 16384, 8192, 1, -1}) {
        ++transitions;
        result = a.step(count);
        compare(result, b.step(count), "slice status");
        compare(a.data.rpos, b.data.rpos, "read cursor");
        compare(a.output.size(), b.output.size(), "committed output");
        if (a.output.size())
          compareData(a.output.c_str(), b.output.c_str(), a.output.size(), "writer");
        compare(a.sum.usize(), b.sum.usize(), "digest cursor");
        sameDecoder(a.decoder.dec, b.decoder.dec);
        sameVM(a.decoder.pp.z, b.decoder.pp.z);
#if ZPAQ_A64_POLICY == 3 && !defined(ZPAQ_A64_NO_PARTIAL_HINT) &&                              \
    !defined(ZPAQ_A64_NO_REPEAT) && !defined(ZPAQ_A64_NO_LITERALS) &&                          \
    !defined(ZPAQ_A64_IMMEDIATE_P) && !defined(ZPAQ_A64_SCHEDULE_ALL) && !defined(DEBUG)
        if (first == 16384 && limit == size)
          require(!b.decoder.pp.z.rcode, "late publication on the last short slice");
#endif
        if (result != 1)
          break;
      }
      compare(result, limit == size ? 0 : -1, "end or refusal");
      if (result < 0)
        ++failures;
      else {
        char x[21], y[21];
        a.decoder.readSegmentEnd(x);
        b.decoder.readSegmentEnd(y);
        compareData(x, y, 21, "trailer");
        require(y[0] == 1 && b.output.size() == size, "segment size");
        compareData(input.c_str(), b.output.c_str(), size, "whole output");
        compareData(b.sum.result(), y + 1, 20, "digest");
      }
    }
  std::printf("PCOMP 13 slice sizes, %u transitions and %u output limits OK\n", transitions,
              failures);
}

static void warmClient(const Bytes& code) {
  ZPAQL z;
  program(z, code, true, 0, 7);
  libzpaq::a64::codeCache();
  z.rcode_size = -1 - libzpaq::a64::postWarmup;
  const U32 prefix = 0x01555554u;
  require(!DeferredLiterals::opening(z, reinterpret_cast<const U8*>(&prefix), sizeof prefix),
          "warm cache literal hint");
  compare<size_t>(16384, DeferredLiterals::partialWork(z, 31905, 16384, true),
                  "warm scheduling");
  z.rcode_size = libzpaq::a64::policy::delay(142826 - 16384);
  compare<size_t>(15521, DeferredLiterals::partialWork(z, 15521, 16384, false),
                  "warm continuation");
}

int main() try {
  auto code = lazy();
  opening(code);
  slices(code);
  runs(code);
  reject(code);
  offsets(code);
  partialStream();
  warmClient(code);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
