// Differential test of all passes, block parameters and forced stack homes.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include <array>

using namespace observer;
namespace jit = libzpaq::a64;
namespace opt = jit::ssa;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static size_t count = 0, tests = 0, abi = 0;
static opt::Stats seen;
static bool execute(ZPAQL& z, U32 x, bool reference) {
  try {
    if (reference)
      runSteps(z, x, 100000);
    else
      z.run(x);
  } catch (const std::runtime_error& e) {
    if (std::string(e.what()) != "ZPAQL execution error") throw;
    return false;
  }
  return true;
}
static void runAbi(ZPAQL& a, ZPAQL& b, U32 x) {
  jit::VmFrame frame{x,
                     b.b,
                     b.c,
                     b.d,
                     U32(b.f),
                     U32(b.bufptr),
                     reinterpret_cast<U8*>(&b.outbuf[0]),
                     U32(b.outbuf.size()),
                     0};
  AbiArgs args{std::uintptr_t(&frame), std::uintptr_t(&b.m[0]), std::uintptr_t(&b.h[0]),
               std::uintptr_t(&b.r[0])};
  std::uintptr_t result = 1;
  require(!zpaq_test_abi(b.rcode, args.data(), &result) && !result, "spill ABI");
  b.a = frame.a;
  b.b = frame.b;
  b.c = frame.c;
  b.d = frame.d;
  b.f = int(frame.f);
  b.bufptr = int(frame.pos);
  b.pc = b.hbegin + int(frame.pc);
  runSteps(a, x);
  sameVM(a, b);
  ++abi;
}
static opt::Stats exercise(const std::string& id, const Bytes& code, opt::Options options,
                           int expectedFusions = -1, bool checkABI = false, U8 mb = 5, U8 hb = 4) {
  location = id + " passes=" + std::to_string(options.passes) +
             " registers=" + std::to_string(options.registers);
  jit::FlowGraph graph(code);
  opt::Plan plan(graph, options);
  opt::Stats stats;
  auto words = jit::VmCompiler(mb, hb).compile(plan, &stats);
  auto image = jit::arena().publish(words);
  require(bool(image), "missing SSA image");
  if (expectedFusions >= 0)
    compare(int(stats.fused),
            expectedFusions && options.has(opt::compareBranch) ? expectedFusions : 0,
            "branch fusion");
  if (options.registers == 5) require(!stats.spills, "unnecessary spill");
  seen.fused += stats.fused;
  seen.loads += stats.loads;
  seen.grouped += stats.grouped;
  seen.folded += stats.folded;
  seen.unmasked += stats.unmasked;
  seen.dead += stats.dead;
  seen.copies += stats.copies;
  seen.phis += stats.phis;
  seen.stackStores += stats.stackStores;
  seen.stackLoads += stats.stackLoads;
  ZPAQL a, b;
  StringBuffer x, y;
  program(a, code, true, hb, mb);
  program(b, code, true, hb, mb);
  a.outbuf.resize(2);
  b.outbuf.resize(2);
  a.output = &x;
  b.output = &y;
  b.rcode = image.start;
  b.rcode_size = image.bytes;
  ++count;
  for (U32 input : {0u, 1u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 254u, gen()}) {
    for (unsigned i = 0; i < a.m.size(); ++i) a.m[i] = b.m[i] = U8(gen());
    for (unsigned i = 0; i < a.h.size(); ++i) a.h[i] = b.h[i] = gen();
    for (unsigned i = 0; i < a.r.size(); ++i) a.r[i] = b.r[i] = gen();
    a.f = b.f = input & 1;
    a.b = b.b = input + 27;
    a.c = b.c = ~input;
    a.d = b.d = input * 17;
    const bool completed = execute(a, input, true);
    require(execute(b, input, false) == completed, "different trap");
    sameVM(a, b);
    if (checkABI) runAbi(a, b, input);
    ++tests;
  }
  a.flush();
  b.flush();
  compare(x.size(), y.size(), "output size");
  compareData(x.c_str(), y.c_str(), x.size(), "output value");
  return stats;
}
static void cases(opt::Options options) {
  for (U8 j : {39, 47}) {
    for (U8 test : {223, 231, 239}) {
      exercise("F discarded", {test, 1, j, 1, 9, 223, 17, 56, 0}, options, 1);
      exercise("F live", {test, 1, j, 1, 9, 56, 0}, options, 0);
      exercise("F live on one path", {test, 1, j, 2, 223, 0, 56, 0}, options, 0);
      exercise("F live to output", {test, 1, j, 1, 9, 57, 57, 223, 1, 56, 0}, options, 0);
      exercise("F live to error", {test, 1, j, 1, 0, 223, 17, 56, 0}, options, 0);
      exercise("alternate branch entry", {j, 2, test, 1, j, 1, 9, 223, 1, 56, 0}, options, 0);
    }
    exercise("overlap", {j, 1, 71, 57, 57, 56, 0}, options, 0);
    exercise("loop phi", {79, 5, 10, 8, 223, 0, 8, 47, 249, 56, 0}, options, 0, true);
    exercise("join mask", {j, 4, 79, 3, 63, 2, 79, 24, 68, 96, 56, 0}, options, 0);
    exercise("join unbounded", {j, 4, 79, 3, 63, 2, 79, 250, 68, 96, 56, 0}, options, 0);
    exercise("join carry", {79, 250, j, 2, 79, 31, 9, 68, 56, 0}, options, 0);
    auto mid = exercise("mid run entry", {j, 2, 9, 9, 9, 9, 56, 0}, options, 0);
    compare(mid.grouped, options.has(opt::runs) ? 2u : 0u, "intermediate target");
  }
  exercise("stack slots", {223, 3,  16, 72, 79, 19, 41, 42, 76,  48,  59, 60,
                           16,  89, 90, 8,  55, 1,  23, 1,  130, 172, 56, 0},
           options, 0, true);
  exercise("OUT resume", {8, 16, 24, 57, 57, 57, 32, 40, 48, 57, 57, 57, 56, 0}, options, 0);
  exercise("copy cycle", {75, 91, 65, 79, 9, 68, 71, 234, 56, 0}, options, 0, true);
  exercise("copy dies", {65, 79, 15, 56, 0}, options, 0);
  exercise("low bits", {175, 31, 72, 68, 175, 15, 88, 70, 56, 0}, options, 0);
  exercise("tight", {79, 3, 87, 3, 95, 9, 100, 96, 109, 112, 60, 59, 48, 41, 32, 56, 0}, options, 0,
           false, 0, 0);
  for (U8 swap : {8, 16, 24, 32, 40, 48}) {
    auto t = exercise("double swap", {79, 7, 71, 42, swap, swap, 57, 56, 0}, options, 0);
    require(!t.grouped, "swap combined");
  }
  for (U8 op : {1, 2, 9, 10, 17, 18, 25, 26, 33, 34, 41, 42, 49, 50}) {
    for (int length : {127, 128}) {
      Bytes code(length, op);
      code.insert(code.end(), {56, 0});
      auto t = exercise("repeat", code, options, 0);
      compare(t.grouped, options.has(opt::runs) ? U32(length - 1) : 0u, "repeat length");
    }
  }
  for (U8 op : {135, 143, 151, 159, 167, 175, 183, 191, 199, 207, 215, 223, 231, 239})
    exercise("fold", {71, 65, 71, 255, 3, op, 0, op, 255, 56, 0}, options, 0);
}
static void randomPrograms() {
  std::mt19937 rng(77153);
  for (int trial = 0; trial < 1536; ++trial) {
    Bytes code;
    for (int i = 0; i < 36; ++i) {
      U8 op = U8(rng() % 240);
      if (!op || (op < 56 && (op % 8 == 5 || op % 8 == 6)) || op == 56 || op == 58 || op == 61 ||
          op == 62 || op == 63 || (op >= 120 && op < 128))
        op = 71;
      if (op == 39 || op == 47)
        code.insert(code.end(), {op, 2, 71, U8(rng())});
      else {
        code.push_back(op);
        if (op % 8 == 7) code.push_back(U8(rng()));
      }
    }
    code.insert(code.end(), {56, 0});
    exercise("random=" + std::to_string(trial), code, {U32(trial % 128), unsigned(trial % 5 + 1)},
             -1, false, rng() % 8, rng() % 8);
  }
}
int main() try {
  for (U32 mask : {0u, 127u, 1u, 2u, 4u, 8u, 16u, 32u, 64u, 126u, 125u, 123u, 119u, 111u, 95u, 63u})
    for (unsigned budget : {5u, 2u, 1u}) cases({mask, budget});
  for (int n : {4095, 4096, 8191}) {
    Bytes code(n, 33);
    code.insert(code.end(), {56, 0});
    auto t = exercise("Imm12 split", code, {opt::all, 1});
    compare(t.grouped, U32(n - (n + 4094) / 4095), "split run");
  }
  randomPrograms();
  std::printf(
      "SSA programs=%zu transitions=%zu ABI=%zu phis=%u folded=%u masks=%u dead=%u copies=%u "
      "fused=%u loads=%u grouped=%u stores=%u reloads=%u arena=%zu\n",
      count, tests, abi, seen.phis, seen.folded, seen.unmasked, seen.dead, seen.copies, seen.fused,
      seen.loads, seen.grouped, seen.stackStores, seen.stackLoads, jit::arena().used());
  require(seen.phis && seen.folded && seen.unmasked && seen.dead && seen.copies && seen.fused &&
              seen.loads && seen.grouped && seen.stackStores && seen.stackLoads,
          "missing pass");
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
} catch (jit::Rejection reason) {
  std::fprintf(stderr, "%s rejection=%d\n", location.c_str(), int(reason));
  return 2;
} catch (jit::FlowFailure f) {
  std::fprintf(stderr, "%s %s@%u\n", location.c_str(), jit::describe(f.issue), f.pc);
  return 3;
}
