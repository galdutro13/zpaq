#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include <fstream>

using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static bool disabled = false;
static void checkMode(ZPAQL& z, bool expected) {
  require((z.rcode != nullptr) == (expected && !disabled), "unexpected HCOMP route");
}
static void vmTests() {
  unsigned ops = 0, steps = 0;
  for (unsigned op = 1; op < 240; ++op) {
    if ((op < 56 && (op % 8 == 5 || op % 8 == 6)) || op == 39 || op == 47 || op == 57 || op == 58 ||
        op == 61 || op == 62 || op == 63 || (op >= 120 && op < 128))
      continue;
    location = "opcode=" + std::to_string(op);
    Bytes bytes{U8(op)};
    if (op % 8 == 7) bytes.push_back(U8(gen()));
    bytes.push_back(56);
    bytes.push_back(0);
    ZPAQL a, b;
    program(a, bytes);
    program(b, bytes);
    ++ops;
    for (int t = 0; t < 257; t++) {
      for (unsigned j = 0; j < a.r.size(); ++j) a.r[j] = b.r[j] = gen();
      for (unsigned j = 0; j < a.m.size(); ++j) a.m[j] = b.m[j] = U8(gen());
      for (unsigned j = 0; j < a.h.size(); ++j) a.h[j] = b.h[j] = gen();
      a.b = b.b = (t ? gen() : 0);
      a.c = b.c = gen();
      a.d = b.d = gen();
      a.f = b.f = t & 1;
      U32 x = t == 0 ? 0 : t == 1 ? ~0u : gen();
      location = "opcode=" + std::to_string(op) + " transition=" + std::to_string(t) +
                 " input=" + std::to_string(x);
      a.run0(x);
      b.run(x);
      checkMode(b, true);
      sameVM(a, b);
      ++steps;
    }
  }
  std::printf("VM isolated opcodes=%u transitions=%u OK\n", ops, steps);
  require(ops == 210 && steps == 53970, "transition count");
  std::vector<std::string> cases{
      "x0,0ci1,1,1,1,2am",
      "x0,3ci1",
      "x0,2,12,0,7,21,1c0,0,511i2",
      "x0,0w1i1c256ci1,1,1,1,1,1,2ac0,2,0,255i1c0,3,0,0,255i1c0,4,0,0,0,255i1mm16ts19t0",
      "comp 0 0 0 0 1 0 cm 3 1 hcomp c-- *c=a d= 255 *d=c hash hashd halt end",
      "comp 4 8 0 0 1 0 cm 2 1 hcomp b=a a*= 255 a%=b *d=a a=b a/= 0 d++ *d=a halt end",
      "comp 4 4 0 0 1 0 cm 2 1 hcomp a< 128 if a<<= 32 else a>>= 255 endif a&~ 3 a^= 255 halt end",
      "comp 2 3 0 0 1 0 cm 2 1 hcomp b=a a=r 1 a+=b r=a 1 a== 0 if a++ endif halt end"};
  for (const auto& src : cases) {
    ZPAQL a, b, p, q;
    int args[9]{};
    std::string cfg = src[0] == 'x' ? makeConfig(src.c_str(), args) : src;
    Compiler ca(cfg.c_str(), args, a, p, nullptr), cb(cfg.c_str(), args, b, q, nullptr);
    a.inith();
    b.inith();
    for (int i = 0; i < 2048; ++i) {
      U32 x = i < 256 ? i : gen() & 255;
      location = src + " transition=" + std::to_string(i);
      a.run0(x);
      b.run(x);
      checkMode(b, true);
      sameVM(a, b);
    }
  }
  std::puts("HCOMP models=8 transitions=16384 OK");
}

static void directed() {
  unsigned cases = 0;
  auto run = [&](Bytes code, bool compiled, U8 bits = 0) {
    ZPAQL a, b, c;
    program(a, code, false, bits, bits);
    program(b, code, false, bits, bits);
    program(c, code, false, bits, bits);
    for (U32 input : {0u, 1u, 0xffffffffu, 0x7fffffffu, 0x80000000u, 0xabcdefffu}) {
      location = "HCOMP case=" + std::to_string(cases) + " input=" + std::to_string(input);
      a.b = b.b = c.b = ~input;
      a.c = b.c = c.c = input + 1;
      a.d = b.d = c.d = input + 2;
      a.f = b.f = c.f = int(input & 1);
      a.m[0] = b.m[0] = c.m[0] = U8(input ^ 171);
      a.h[0] = b.h[0] = c.h[0] = ~input;
      a.run0(input);
      b.run(input);
      runSteps(c, input);
      checkMode(b, compiled);
      sameVM(a, b);
      sameVM(a, c);
    }
    ++cases;
  };
  for (U8 k : {0, 1, 31, 32, 33, 255}) {
    for (U8 op : {159, 167, 175, 207, 215, 223, 231, 239}) run({op, k, 56, 0}, true);
  }
  for (U8 op : {8, 16, 24, 32, 40, 48}) {
    run({op, 56, 0}, true);
    run({op, op, 56, 0}, true);
    run({op, op, op, 56, 0}, true);
  }
  for (U8 bits : {0, 1, 4, 8}) {
    run({59, 60, 9, 17, 25, 59, 60, 56, 0}, true, bits);
    run({33, 34, 35, 41, 42, 43, 49, 50, 51, 56, 0}, true, bits);
    run({55, 255, 4, 7, 255, 56, 0}, true, bits);
  }
  run({79, 5, 10, 8, 223, 0, 8, 47, 249, 56, 0}, true);
  run({255, 4, 0, 9, 1, 56, 0}, true);
  run({223, 0, 39, 1, 1, 47, 1, 9, 56, 0}, true);
  run({39, 1, 1, 1, 1, 56, 0}, true);
  for (U8 cmp : {223, 231, 239})
    for (U8 jump : {39, 47}) {
      run({cmp, 127, jump, 1, 9, 223, 7, 56, 0}, true);
      run({39, 2, cmp, 127, jump, 1, 9, 223, 7, 56, 0}, true);
    }
  // Initial linear compiler must decline these *before* any observable effect.
  run({63, 1, 71, 9, 56, 0}, false);  // branch into an operand
  run({63, 1, 0, 56, 0}, false);      // skipped ERROR
  run({56, 1, 0}, false);             // unused tail
  Bytes longest(4094, 1);
  longest.push_back(56);
  longest.push_back(0);
  run(longest, true);
  longest.insert(longest.begin(), 1);
  run(longest, false);
  std::printf("HCOMP directed=%u with single-step oracle OK\n", cases);

  ZPAQL a, b;
  program(a, {57, 1, 57, 2, 57, 56, 0});
  program(b, {57, 1, 57, 2, 57, 56, 0});
  StringBuffer s, t;
  a.output = &s;
  b.output = &t;
  a.outbuf.resize(2);
  b.outbuf.resize(2);
  location = "HCOMP OUT";
  for (int i = 0; i < 515; ++i) {
    a.run0(i);
    b.run(i);
    checkMode(b, true);
    sameVM(a, b);
    compare(s.size(), t.size(), "flush count");
    if (s.size()) compareData(s.c_str(), t.c_str(), s.size(), "flushed");
  }
  a.flush();
  b.flush();
  require(s.size() == 1545 && s.size() == t.size(), "final output");
  compareData(s.c_str(), t.c_str(), s.size(), "final HCOMP output");
  std::puts("HCOMP OUT three bytes per call, 515 calls with capacity two OK");
}

static void inventory() {
  std::ifstream file("tests/aarch64/models.txt");
  require(bool(file), "missing inventory");
  std::string method;
  int tested = 0;
  while (std::getline(file, method)) {
    location = method;
    int args[9]{};
    auto spec = makeConfig(method.c_str(), args);
    ZPAQL a, b, x, y;
    Compiler left(spec.c_str(), args, a, x, nullptr), right(spec.c_str(), args, b, y, nullptr);
    if (!a.header[6]) continue;
    a.inith();
    b.inith();
    for (int i = 0; i < 512; ++i) {
      U32 input = gen() & 255;
      a.run0(input);
      b.run(input);
      sameVM(a, b);
      checkMode(b, true);
    }
    if (!disabled) {
      // Exercise the same complete image through the ABI trampoline.
      const U32 input = 197;
      jit::VmFrame frame{input,
                         b.b,
                         b.c,
                         b.d,
                         U32(b.f),
                         U32(b.bufptr),
                         reinterpret_cast<U8*>(&b.outbuf[0]),
                         U32(b.outbuf.size()),
                         0};
      AbiArgs call{std::uintptr_t(&frame), std::uintptr_t(&b.m[0]), std::uintptr_t(&b.h[0]),
                   std::uintptr_t(&b.r[0])};
      std::uintptr_t result = 1;
      require(!zpaq_test_abi(b.rcode, call.data(), &result) && !result, "HCOMP ABI");
      b.a = frame.a;
      b.b = frame.b;
      b.c = frame.c;
      b.d = frame.d;
      b.f = int(frame.f);
      b.bufptr = int(frame.pos);
      b.pc = b.hbegin + int(frame.pc);
      a.run0(input);
      sameVM(a, b);
    }
    ++tested;
  }
  require(tested == 9, "HCOMP inventory count");
  std::printf("HCOMP inventory=%d native=%d interpreter=%d OK\n", tested, disabled ? 0 : tested,
              disabled ? tested : 0);
}

static void delayed() {
#if !defined(ZPAQ_A64_IMMEDIATE)
  const char* model = "comp 0 0 0 0 1 0 cm 1 2 hcomp *d=a hashd halt end";
  ZPAQL x, y, p, q;
  Compiler ca(model, nullptr, x, p, nullptr), cb(model, nullptr, y, q, nullptr);
  Predictor a(x), b(y);
  a.init();
  b.init();
  x.rcode_size = -1;
  require(y.rcode_size == -1 - (1 << 17), "deferred policy");
  location = "short program warm-up";
  for (int i = 0; i < (1 << 17) + 16; ++i) {
    const U32 value = gen() & 255;
    x.run0(value);
    y.run(value);
    sameVM(x, y);
    checkMode(y, i >= (1 << 17));
  }
  std::puts("HCOMP delayed publication at byte 131073, full state OK");
#endif
}

int main(int argc, char** argv) try {
  disabled = argc == 2 && !std::strcmp(argv[1], "--denied");
  std::setbuf(stdout, nullptr);
  vmTests();
  directed();
  inventory();
  delayed();
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "ERROR %s\n", e.what());
  return 1;
}
