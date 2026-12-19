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
int main() try {
  auto code = lazy();
  runs(code);
  reject(code);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
