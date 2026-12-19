// Independent linear translation, reachability, and one-instruction interpreter.
#include "observe.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include <algorithm>
#include <array>
using namespace observer;
namespace jit = libzpaq::a64;
using jit::FlowGraph;
using jit::FlowIssue;

void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static size_t directOK = 0, tested = 0;
static std::string execute(ZPAQL& z, U32 value, bool step) {
  try {
    if (step)
      runSteps(z, value, 200000);
    else
      z.run(value);
  } catch (const std::runtime_error& err) {
    if (std::string(err.what()) != "ZPAQL execution error") throw;
    return err.what();
  }
  return {};
}
static void exercise(std::string name, const Bytes& code, bool post = false, int expectDirect = -1,
                     const char* audit = nullptr) {
  location = name;
  const FlowGraph graph(code);
  jit::Image linear;
  try {
    linear = jit::arena().publish(jit::VmCompiler(5, 4).direct(code));
    require(bool(linear), "arena full in direct reference");
  } catch (jit::Rejection) {
  }
  if (expectDirect >= 0) require(bool(linear) == bool(expectDirect), "direct coverage changed");
  ZPAQL a, b, c;
  StringBuffer x, y, z;
  program(a, code, post);
  program(b, code, post);
  program(c, code, post);
  a.outbuf.resize(3);
  b.outbuf.resize(3);
  c.outbuf.resize(3);
  a.output = &x;
  b.output = &y;
  c.output = &z;
  if (linear) {
    c.rcode = linear.start;
    c.rcode_size = linear.bytes;
    ++directOK;
  }
  ++tested;
  for (U32 input : {0u, 1u, 0xffffffffu, 0x7fffffffu, 0x80000000u, 0xfedcba98u, gen()}) {
    a.f = b.f = c.f = input & 1;
    a.b = b.b = c.b = input + 3;
    a.c = b.c = c.c = ~input;
    a.d = b.d = c.d = input << 2;
    const auto err = execute(a, input, true);
    require(execute(b, input, false) == err, "different failure");
    require(b.rcode != nullptr, "IR fallback on supported program");
    sameVM(a, b);
    if (linear) {
      require(execute(c, input, false) == err, "direct failure");
      sameVM(a, c);
    }
  }
  a.flush();
  b.flush();
  c.flush();
  compare(x.size(), y.size(), "OUT size");
  compareData(x.c_str(), y.c_str(), x.size(), "OUT value");
  if (linear) {
    compare(x.size(), z.size(), "direct OUT size");
    compareData(x.c_str(), z.c_str(), x.size(), "direct OUT value");
  }
  if (audit)
    std::printf(
        "audit %s source=%zu reachable=%zu blocks=%zu bytes=%d direct=%d native=1 reason=%s\n",
        name.c_str(), code.size(), graph.order.size(), graph.blocks.size(), b.rcode_size,
        int(bool(linear)), audit);
}
static void auditCases() {
  exercise("entry_operand", {63, 1, 71, 9, 56, 0}, false, 0, "target-at-operand");
  exercise("dead_invalid", {63, 1, 0, 56, 0}, false, 0, "unreachable-error");
  exercise("dead_tail", {56, 1, 0}, false, 0, "unreachable-tail");
  exercise("out_h", {57, 56, 0}, false, 1, "OUT-with-continuation");
  Bytes big(4095, 1);
  big.push_back(56);
  big.push_back(0);
  exercise("long4097", big, false, 0, "extended-length");
}
static void boundaries() {
  // PCs 2 and 3 are both live. PC 3 is an operand on the other path.
  exercise("live overlap", {39, 1, 71, 9, 56, 0}, false, 0);
  exercise("live overlap OUT", {47, 1, 71, 57, 57, 56, 0}, true, 0);
  exercise("live overlap and join",
           {39, 1, 71, 63, 9, 1, 56, 58, 58, 58, 58, 58, 58, 58, 57, 56, 0}, true, 0);
  exercise("exit at final byte", {255, 4, 0, 58, 56}, true, 0);
  exercise("last legal short target", {47, 3, 71, 91, 1, 56, 0});
  exercise("counted loop", {79, 5, 10, 8, 223, 0, 8, 47, 249, 56, 0});
  exercise("two joins", {223, 0, 39, 1, 1, 47, 1, 9, 56, 0});
  exercise("trap after writes", {57, 57, 57, 1, 0, 56, 0}, true, 0);
  exercise("explicit ERROR", {0}, false, 0);
  exercise("reserved dead instruction", {63, 1, 58, 56, 0}, false, 0);
  exercise("dead missing operand", {56, 255, 0}, true, 0);
  exercise("skipped 57 literal", {71, 57, 56, 0}, false, 1);
  Bytes far(65527, 58);
  const size_t target = far.size() - 2;
  far[0] = 255;
  far[1] = U8(target);
  far[2] = U8(target >> 8);
  far[target] = 56;
  far.back() = 0;
  exercise("maximal header sparse", far, false, 0);
  Bytes last(65535, 58);
  last[0] = 255;
  last[1] = 254;
  last[2] = 255;
  last.back() = 56;
  const FlowGraph graph(last);
  require(graph.order.size() == 2 && graph.order.back() == 65534, "max legal LJ");
  require(!jit::VmCompiler(0, 0).compile(graph).empty(), "max legal target emission");
  // Deliberately do not run the nonterminating image. Only the test oracle has a budget.
  FlowGraph cycle(Bytes{63, 254, 0});
  require(cycle.order.size() == 1 && cycle.nodes[0].target == 0, "entry backedge");
  ZPAQL z;
  program(z, {63, 254, 0});
  bool limited = false;
  try {
    runSteps(z, 0, 41);
  } catch (const std::runtime_error& e) {
    limited = std::string(e.what()).find("step budget") != std::string::npos;
  }
  require(limited, "oracle budget");
}
static void effects() {
  using E = jit::Effect;
  using I = jit::IndexMode;
  FlowGraph g(Bytes{55, 23, 7, 23, 101, 107, 60, 33, 223, 0, 47, 1, 57, 56, 0});
  auto check = [&](int pc, U32 uses, U32 defs, I read = I::none, I write = I::none) {
    auto e = g.nodes[pc].effects;
    require(e.uses == uses && e.defs == defs && e.read == read && e.write == write,
            "bad use/def at PC");
  };
  check(0, E::A, E::R, I::none, I::byLiteral);
  check(2, E::R, E::A, I::byLiteral);
  check(4, E::C | E::B | E::M, E::M, I::byC, I::byB);
  check(5, E::D | E::C, E::M, I::none, I::byC);
  check(6, E::A | E::D | E::H, E::H, I::byD, I::byD);
  check(7, E::M | E::B, E::M, I::byB, I::byB);
  check(8, E::A, E::F);
  check(10, E::F, 0);
  check(12, E::visible, E::Output | E::Error);
  check(13, E::visible, 0);
  require(g.nodes[13].incoming == 2 && g.nodes[13].leader, "join lost");
}
struct EffectSink : Writer {
  ZPAQL& z;
  size_t count = 0;
  explicit EffectSink(ZPAQL& z) : z(z) {}
  void put(int) override { fail("unexpected put"); }
  void write(const char*, int n) override {
    require(!z.rcode && z.rcode_size == -1, "rejected after first external effect");
    count += size_t(n);
  }
};
static void rejected(const Bytes& code, FlowIssue expected, U32 pc, bool run = false) {
  jit::FlowFailure why;
  auto before = jit::arena().used();
  auto image = jit::compileVm(code, 5, 4, &why);
  require(!image && why.issue == expected && why.pc == pc && jit::arena().used() == before,
          "wrong decline or partial publication");
  if (run) {
    ZPAQL a, b;
    program(a, code, true);
    program(b, code, true);
    StringBuffer s;
    EffectSink out(b);
    a.outbuf.resize(1);
    b.outbuf.resize(1);
    a.output = &s;
    b.output = &out;
    auto ea = execute(a, 61, true);
    auto eb = execute(b, 61, false);
    require(ea == eb && !b.rcode && b.rcode_size == -1, "rejected outcome");
    sameVM(a, b);
    compare(s.size(), out.count, "effect count after refusal");
  }
  std::printf("reject %s pc=%u source=%zu pre-effect OK\n", jit::describe(expected), pc,
              code.size());
}
static void refusal() {
  using F = FlowIssue;
  location = "invalid CFG";
  rejected({}, F::empty, 0);
  rejected(Bytes(65536, 56), F::programLimit, 0);
  rejected({57, 58, 56, 0}, F::invalidOpcode, 1, true);
  rejected({57, 255, 0}, F::truncated, 1);
  rejected({57, 39}, F::truncated, 1);
  rejected({57, 1}, F::fallThrough, 1);
  rejected({57, 63, 127, 56, 0}, F::target, 1, true);
  rejected({57, 63, 128, 56, 0}, F::target, 1, true);
  rejected({57, 255, 5, 0, 0}, F::target, 1, true);
  rejected({57, 47, 100, 56, 0}, F::target, 1, true);
  Bytes oversized(4096, 57);
  oversized.push_back(56);
  oversized.push_back(0);
  rejected(oversized, F::encodingLimit, jit::noPc, true);
}
static void randomized() {
  // Acyclic, forward-only branches. Include conditional entries into operands.
  for (int i = 0; i < 576; ++i) {
    Bytes code;
    for (int j = 0; j < 8; ++j) {
      code.push_back(U8(216 + (gen() % 3) * 8 + 7));
      code.push_back(U8(gen()));
      code.push_back(gen() % 2 ? 39 : 47);
      code.push_back(i < 384 ? 1 : 2);
      code.push_back(71);
      code.push_back(std::array<U8, 8>{1, 9, 17, 25, 57, 33, 59, 60}[gen() % 8]);
      code.push_back(U8(128 + gen() % 11 * 8 + gen() % 7));
      code.push_back(U8(64 + gen() % 7 * 8 + gen() % 7));
    }
    code.push_back(56);
    code.push_back(0);
    exercise("seeded-" + std::to_string(i), code, i & 1, i >= 384);
  }
}
int main() {
  auditCases();
  boundaries();
  effects();
  refusal();
  randomized();
  std::printf("flow cases=%zu transitions=%zu direct=%zu random=576 OK\n", tested, tested * 7,
              directOK);
}
