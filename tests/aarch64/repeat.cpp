// Match-copy loop, including callbacks between two copies and PC restart.
#include "observe.hpp"
#include <array>
using namespace observer;
void libzpaq::error(const char* message) {
  throw std::runtime_error(message);
}

namespace {
struct Sink final : Writer {
  struct Stop {};
  ZPAQL& z;
  unsigned mutate = 0, reject = 0;
  Bytes bytes;
  std::vector<std::array<U32, 7>> state;
  explicit Sink(ZPAQL& z) : z(z) {}
  void put(int) override {
    fail("unexpected put");
  }
  void write(const char* p, int n) override {
    state.push_back({z.a, z.b, z.c, z.d, U32(z.pc - z.hbegin), U32(z.f), U32(z.bufptr)});
    bytes.insert(bytes.end(), p, p + n);
    if (state.size() == mutate)
      z.header[z.hbegin + 6] = 68; // A=*B instead of A=*C
    if (state.size() == reject)
      throw Stop{};
  }
  void reset() {
    bytes.clear();
    state.clear();
    mutate = reject = 0;
  }
};

unsigned long transitions = 0, writes = 0, refused = 0, changed = 0;
void cases(unsigned bits, int capacity) {
  const Bytes code = {67, 239, 0, 47, 8, 26, 69, 96, 17, 9, 57, 63, 243, 56, 0};
  ZPAQL a, b;
  program(a, code, true, 1, bits);
  program(b, code, true, 1, bits);
  a.outbuf.resize(capacity);
  b.outbuf.resize(capacity);
  Sink left(a), right(b);
  a.output = &left;
  b.output = &right;
  for (int length : {0, 1, 2, 4, 7, 8, 9, 15, 16, 17, 23, 31, 65, 127, 319, 553})
    for (int distance : {-129, -15, -1, 0, 1, 2, 3, 4, 7, 8, 13, 15, 16, 17, 33, 64, 128, 131})
      for (int edge : {1, 4, 15, 32, 129})
        for (unsigned event : {0, 1, 2, 3}) {
          location = std::to_string(++transitions);
          left.reset();
          right.reset();
          left.reject = right.reject = event == 1 ? 1 : event == 2 ? 3 : 0;
          left.mutate = right.mutate = event == 3;
          a.header[a.hbegin + 6] = b.header[b.hbegin + 6] = 69;
          for (size_t i = 0; i < a.m.size(); ++i)
            a.m[i] = b.m[i] = U8(gen());
          a.bufptr = b.bufptr = event == 3 ? capacity - 1 : int(gen() % capacity);
          for (int i = 0; i < a.bufptr; ++i)
            a.outbuf[i] = b.outbuf[i] = char(gen());
          a.b = b.b = U32(-edge);
          a.c = b.c = U32(-edge - distance);
          a.d = b.d = length;
          a.f = b.f = gen() & 1;
          a.rcode_size = b.rcode_size = -1024;
          auto execute = [](ZPAQL& z, bool step) {
            try {
              if (step)
                runSteps(z, 0);
              else
                z.run0(0);
            } catch (const Sink::Stop&) {
              return true;
            }
            return false;
          };
          const bool stopped = execute(a, true);
          compare(stopped, execute(b, false), "writer failure");
          sameVM(a, b);
          compare(a.rcode_size, b.rcode_size, "defer");
          compareTable(a.header, b.header, "header");
          require(left.state == right.state, "observable OUT");
          require(left.bytes == right.bytes, "written");
          refused += stopped;
          changed += left.mutate && !left.state.empty();
          writes += left.state.size();
        }
  a.output = b.output = nullptr;
}
} // namespace
int main() try {
  for (auto bits : {0, 1, 2, 4, 6, 7, 10})
    for (auto capacity : {1, 2, 7, 9, 16, 17, 32, 129, 1024})
      cases(bits, capacity);
  require(refused && changed, "incomplete writer coverage");
  std::printf("ring %lu transitions, %lu callbacks, %lu exceptions, %lu code changes OK\n",
              transitions, writes, refused, changed);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
