// Dump mode is also compiled against the untouched baseline library.
// Each byte of VM state, memory and output is compared across executables.
#include "observe.hpp"
#include <string_view>
using namespace observer;
void libzpaq::error(const char* text) {
  throw std::runtime_error(text);
}
static bool dump;
static unsigned calls, invalid, writes, failures;
static void data(std::string& s, ZPAQL& z) {
  auto append = [&](auto* p, size_t n) {
    s.append(reinterpret_cast<const char*>(p), sizeof(*p) * n);
  };
  const U32 registers[]{z.a, z.b, z.c, z.d, U32(z.f), U32(z.pc - z.hbegin), U32(z.bufptr)};
  append(registers, 7);
  append(&z.m[0], z.m.size());
  append(&z.h[0], z.h.size());
  append(&z.r[0], z.r.size());
  append(&z.outbuf[0], z.bufptr);
}
struct Observer final : Writer {
  ZPAQL& z;
  int throwAt;
  int n = 0;
  bool skip = false;
  std::string log;
  Observer(ZPAQL& z, int at) : z(z), throwAt(at) { z.output = this; }
  void put(int) override { fail("put"); }
  void write(const char* p, int len) override {
    data(log, z);
    require(p == &z.outbuf[0] && len == z.bufptr && len == z.outbuf.isize(), "flush");
    ++n;
    if (n == throwAt) throw std::runtime_error("writer");
    // Force reloads of all registers visible across a callback.
    z.a ^= 0xa3912110;
    z.b -= 17;
    z.c += 0x80000001;
    z.d = ~z.d;
    z.f = !z.f;
    z.r[0] = z.a;
    if (skip) ++z.pc;
  }
};
static void one(const Bytes& code, U32 input, int cap, int throwAt) {
  ZPAQL a, b;
  for (auto* z : {&a, &b}) {
    program(*z, code, true, 4, 5);
    z->outbuf.resize(cap);
    z->b = input + 1;
    z->c = ~input;
    z->d = input - 1;
    z->f = input & 1;
    for (size_t i = 0; i < z->m.size(); ++i) z->m[i] = U8(i * 17 + input);
    for (size_t i = 0; i < z->h.size(); ++i) z->h[i] = U32(i * 8930131) ^ input;
    for (size_t i = 0; i < z->r.size(); ++i) z->r[i] = U32(i * 0x80000011u) + input;
  }
  Observer left(a, throwAt), right(b, throwAt);
  left.skip = right.skip = code == Bytes{57, 1, 1, 56, 0};
  const auto run = [&](ZPAQL& z, bool single) -> std::string {
    try {
      if (single)
        runSteps(z, input);
      else
        z.run0(input);
      return "halt";
    } catch (const std::runtime_error& e) {
      return e.what();
    }
  };
  auto outcome = run(a, false);
  require(outcome == "halt" || outcome == "writer" || outcome == "ZPAQL execution error",
          "outcome");
  compare(outcome, run(b, true), "termination");
  compare(left.n, right.n, "callback count");
  require(left.log == right.log, "callback state");
  sameVM(a, b);
  if (left.skip) compare(a.a, U32((input ^ 0xa3912110) + 1), "cursor reload");
  if (dump) {
    auto record = outcome + left.log;
    data(record, a);
    U32 size = U32(record.size());
    require(fwrite(&size, sizeof(size), 1, stdout) == 1 &&
                fwrite(record.data(), 1, size, stdout) == size,
            "record");
  }
  ++calls;
  writes += left.n;
  invalid += outcome == "ZPAQL execution error";
  failures += outcome == "writer";
}

// Run the same bytes from each reachable entry, including the interior
// of a sequence, and compare truncations against the single-step path.
static void adjacent() {
  location = "adjacent instructions";
  for (U32 x : {0u, 1u, 15u, 31u, 32u, 128u, 255u, 256u, 0x80000000u, 0xffffffffu}) {
    for (U8 n : {0, 1, 31, 32, 64, 127, 128, 255}) {
      for (const auto& seq : {Bytes{7, n, 223, U8(x), 47, 1}, Bytes{67, 239, n, 47, 1},
                              Bytes{66, 215, n, 80}, Bytes{66, 175, n}, Bytes{69, 96, 17, 9}}) {
        auto program = seq;
        program.insert(program.end(), {1, 57, 57, 56, 0});
        one(program, x, 1, 0);
        one(program, x, 2, 1);
        for (unsigned i = 1; i <= seq.size(); ++i)
          one(Bytes(seq.begin(), seq.begin() + i), x, 3, 0);
        for (unsigned entry = 0; entry < seq.size();) {
          auto into = program;
          into.insert(into.begin(), {63, U8(entry)});
          one(into, x, 4, 0);
          entry += (seq[entry] & 7) == 7 ? 2 : 1;
        }
      }
      // Conditional jumps through both ends of the signed 8-bit range.
      Bytes forward{28, 67, 239, n, 47, 127};
      forward.resize(forward.size() + 127, 0);
      forward.insert(forward.end(), {57, 56, 0});
      one(forward, x, 3, 0);
      Bytes backward{63, 122, 57, 56};
      backward.resize(124, 0);
      backward.insert(backward.end(), {28, 67, 239, n, 47, 128, 56, 0});
      one(backward, x, 3, 0);
      one({28, 25, 67, 239, n, 47, 250, 57, 56, 0}, x, 2, 0);
      one({71, 4, 55, n, 2, 55, n, 7, n, 223, 0, 47, 247, 57, 56, 0}, x, 2, 0);
      // Enter at operands by making them instructions in their own right.
      one({63, 1, 7, 57, 223, 56, 47, 0, 56, 0}, x, 1, 0);
      one({63, 2, 66, 215, 57, 80, 56, 0}, x, 1, 0);
    }
  }
}

int main(int argc, char** argv) try {
  dump = argc == 2 && std::string_view(argv[1]) == "--dump";
  for (unsigned op = 0; op < 256; ++op) {
    for (U32 input : {0u, 1u, 31u, 255u, 256u, 0x80000000u, 0xffffffffu}) {
      location = "opcode=" + std::to_string(op) + " input=" + std::to_string(input);
      Bytes code{U8(op)};
      if (op == 255)
        code.insert(code.end(), {3, 0});
      else if ((op & 7) == 7)
        code.push_back(op == 39 || op == 47 || op == 63 ? 0 : U8(input));
      code.insert(code.end(), {57, 1, 9, 17, 25, 57, 57, 56, 0});
      for (int limit : {0, 1, 2}) one(code, input, limit == 1 ? 2 : 1, limit);
      one(code, input, 5, 0);
    }
  }
  for (U32 x : {0u, 1u, 255u, 0xffffffffu}) {
    one({255, 255, 255, 0}, x, 2, 0);
    one({57, 255, 4, 0, 57, 0}, x, 1, 0);
    one({57, 57, 57, 0}, x, 3, 1);
    one({57, 1, 1, 56, 0}, x, 1, 0);
    one({79, 5, 10, 8, 223, 0, 8, 47, 249, 56, 0}, x, 1, 0);
    for (U8 k : {8, 16, 24, 32, 40, 48}) one({k, k, 57, 56, 0}, x, 1, 0);
  }
  adjacent();
  require(invalid && failures && writes, "missing outcome");
  std::fprintf(dump ? stderr : stdout,
               "256 opcodes, %u calls, errors=%u observable writes=%u exceptions=%u OK\n", calls,
               invalid, writes, failures);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
