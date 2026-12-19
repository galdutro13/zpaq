// Emit text and words independently, for comparison with the platform assembler.
#include "libzpaq/aarch64/fragments.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <vector>

using namespace libzpaq::a64;
using std::to_string;
static_assert(!std::is_convertible_v<WReg, XReg> && !std::is_convertible_v<XReg, WReg>);
static_assert(!std::is_convertible_v<int, Imm12> && !std::is_convertible_v<int, WReg>);
static_assert(!std::is_convertible_v<Imm16, Imm12>);

static unsigned rejects = 0;

static void ensure(bool ok, const char* reason) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", reason);
    std::exit(1);
  }
}
template <class F>
void reject(Rejection expected, F attempt) {
  try {
    attempt();
  } catch (Rejection why) {
    ensure(why == expected, "wrong rejection");
    ++rejects;
    return;
  }
  ensure(false, "missing rejection");
}

struct Probe : Fragments {
  void invalidComponent() {
    i = 256;
    cmPredict();
  }
  void invalidShift() {
    rowbits = 32;
    findRow();
  }
  void invalidLane() {
    lane = 3;
    mixPredQuad();
  }
  void invalidTail() {
    mul = 3;
    tailLoad();
  }
  void invalidWidth() {
    bits = 33;
    cmPredict();
  }
  void invalidRow() {
    i = 26;
    saveHistoryRow();
  }
  void invalidRate() {
    rate = 256;
    mix2Update();
  }
};

static void invalid() {
  using enum Rejection;
  reject(capacity, [] { Assembler(1).reserve(1, 2); });
  reject(capacity, [] { Assembler(1).reserve(1, 1, 2); });
  reject(operand, [] { WReg(18); });
  reject(operand, [] { Assembler().storeSpill(WReg(4), 5); });
  reject(operand, [] { Assembler().loadSpill(WReg(5), ~Word(0)); });
  reject(operand, [] { XReg(18); });
  reject(operand, [] { WReg(31); });
  reject(operand, [] { XReg(32); });
  reject(operand, [] { WReg(-1); });
  reject(operand, [] { Imm16(65536); });
  reject(operand, [] { Imm5(32); });
  reject(operand, [] { Imm12(4096); });
  reject(operand, [] { Imm12(std::uint64_t(1) << 33); });
  reject(operand, [] { Assembler().lowBits(WReg(1), WReg(2), 33); });
  reject(operand, [] { Assembler().bfxil(WReg(1), WReg(2), 0); });
  reject(operand, [] { Assembler().cset(WReg(0), Cond(16)); });
  reject(operand, [] { Assembler().ldp(WReg(1), WReg(1), {XReg(0), 0}); });
  reject(operand, [] { Assembler().ldr(XReg(2), {XReg(0), 4096 * 8}); });
  reject(operand, [] { Assembler().str(WReg(2), {XReg(0), -4}); });
  reject(operand, [] { Assembler().stp(WReg(1), WReg(2), {XReg(0), -260}); });
  reject(operand, [] { Assembler().stp(WReg(1), WReg(2), {XReg(0), 256}); });
  reject(operand, [] { Assembler().nextByte(WReg(2), XReg(2)); });
  reject(operand, [] { Assembler().cmp(wzr, Imm12(0)); });
  reject(operand, [] { Assembler().sub(wzr, WReg(1), Imm12(0)); });
  reject(alignment, [] { Assembler().ldr(WReg(0), {XReg(1), 3}); });
  reject(alignment, [] { Assembler().str(XReg(1), {XReg(1), 4}); });
  reject(alignment, [] { Assembler().ldp(WReg(0), WReg(1), {XReg(1), 2}); });
  reject(alignment, [] { branchField<19>(6); });
  reject(alignment, [] { branchField<26>(-3); });
  reject(capacity, [] { Assembler a(0); });
  reject(capacity, [] {
    Assembler a;
    a.reserve(65537);
  });
  reject(capacity, [] {
    Assembler a(1);
    a.ret();
    a.ret();
  });
  reject(capacity, [] {
    Assembler a(1);
    a.ret();
    a.finish();
    a.ret();
  });
  reject(capacity, [] {
    Assembler a;
    a.finish();
  });
  reject(label, [] {
    Assembler a;
    a.b(a.label());
    a.finish();
  });
  reject(label, [] {
    Assembler a, b;
    a.b(b.label());
  });
  reject(label, [] {
    Assembler a;
    auto l = a.label();
    a.bind(l);
    a.bind(l);
  });
  reject(label, [] {
    Assembler a;
    auto l = a.label();
    a.b(l);
    a.bind(l);
    a.finish();
  });
  reject(operand, [] { Probe().invalidComponent(); });
  reject(operand, [] { Probe().invalidShift(); });
  reject(alignment, [] { Probe().invalidLane(); });
  reject(operand, [] { Probe().invalidTail(); });
  reject(operand, [] { Probe().invalidWidth(); });
  reject(operand, [] { Probe().invalidRate(); });
  reject(operand, [] { Probe().invalidRow(); });
  reject(operand, [] { field<1, 32, 10>(0); });
  reject(branch, [] { branchField<19>(1048576); });
  reject(branch, [] { branchField<19>(-1048580); });
  reject(branch, [] { branchField<26>(134217728); });
  reject(branch, [] { branchField<26>(-134217732); });
  reject(branch, [] {
    Assembler a(262145);
    auto dest = a.label();
    a.b(Cond::lo, dest);
    while (a.size() < 262144) a.ret();
    a.bind(dest);
    a.ret();
    a.finish();
  });
  reject(operand, [] {
    Assembler a(65537);
    auto dest = a.label();
    a.wordIndex(WReg(0), dest);
    while (a.size() < 65536) a.ret();
    a.bind(dest);
    a.ret();
    a.finish();
  });
  Assembler a(1);
  a.ret();
  reject(capacity, [&] { a.ret(); });
  ensure(a.size() == 1, "write past limit");
}

static Words generate(std::vector<std::string>& lines) {
  Assembler a(200000);
  auto point = a.label(), end = a.label();
  a.bind(point);
  auto line = [&](const std::string& s) { lines.push_back(s); };
  a.b(point);
  line("1: b 1b");
  a.b(end);
  line("b 2f");
  a.cbz(WReg(17), end);
  line("cbz w17, 2f");
  a.cbnz(WReg(8), point);
  line("cbnz w8, 1b");
  a.wordIndex(WReg(0), point);
  line("movz w0, #0");
  a.wordIndex(WReg(5), end);
  line("movz w5, #6");
  a.bind(end);
  a.ret();
  line("2: ret");
  a.openSpills();
  line("sub sp, sp, #32");
  for (Word s = 0; s < 5; ++s) {
    a.storeSpill(WReg(17), s);
    line("str w17, [sp, #" + to_string(4 * s) + "]");
    a.loadSpill(WReg(4), s);
    line("ldr w4, [sp, #" + to_string(4 * s) + "]");
  }
  a.closeSpills();
  line("add sp, sp, #32");
  for (const auto& [cond, name] : std::vector<std::pair<Cond, std::string>>{{Cond::eq, "eq"},
                                                                            {Cond::ne, "ne"},
                                                                            {Cond::lo, "lo"},
                                                                            {Cond::hi, "hi"},
                                                                            {Cond::hs, "hs"},
                                                                            {Cond::ls, "ls"}}) {
    a.b(cond, point);
    line("b." + name + " 1b");
    a.cset(WReg(8), cond);
    line("cset w8, " + name);
    a.csel(WReg(4), WReg(11), wzr, cond);
    line("csel w4, w11, wzr, " + name);
  }
  for (unsigned r = 0; r <= 30; r++) {
    if (r == 18) continue;
    const WReg d(r), n(30 - r == 18 ? 0 : 30 - r), m((r + 7) % 18);
    std::string dst = "w" + to_string(r), src = "w" + to_string(n.id()),
                other = "w" + to_string(m.id());
    a.stackPointer(XReg(r));
    line("mov x" + to_string(r) + ", sp");
    a.mov(d, wzr);
    line("mov " + dst + ", wzr");
    a.mov(d, n);
    line("mov " + dst + ", " + src);
    a.mvn(d, n);
    line("mvn " + dst + ", " + src);
    a.cmp(n, m);
    line("cmp " + src + ", " + other);
    auto args = " " + dst + ", " + src + ", " + other;
    a.add(d, n, m);
    line("add" + args);
    a.sub(d, n, m);
    line("sub" + args);
    a.mul(d, n, m);
    line("mul" + args);
    a.udiv(d, n, m);
    line("udiv" + args);
    a.msub(d, n, m, d);
    line("msub" + args + ", " + dst);
    a.bitAnd(d, n, m);
    line("and" + args);
    a.bic(d, n, m);
    line("bic" + args);
    a.orr(d, n, m);
    line("orr" + args);
    a.eor(d, n, m);
    line("eor" + args);
    a.lsl(d, n, m);
    line("lslv" + args);
    a.lsr(d, n, m);
    line("lsrv" + args);
    auto mem = " " + dst + ", [x" + to_string(n.id()) + ", " + other + ", uxtw";
    Indexed ix{XReg(n.id()), m};
    a.ldrb(d, ix);
    line("ldrb" + mem + "]");
    a.strb(d, ix);
    line("strb" + mem + "]");
    a.ldr(d, ix);
    line("ldr" + mem + " #2]");
    a.str(d, ix);
    line("str" + mem + " #2]");
    if (r != n.id()) {
      a.nextByte(d, XReg(n.id()));
      line("ldrb " + dst + ", [x" + to_string(n.id()) + "], #1");
    }
  }
  const WReg d(4), n(11);
  for (unsigned k = 0; k < 65536; ++k) {
    auto number = to_string(k);
    a.movz(d, Imm16(k));
    line("movz w4, #" + number);
    a.movkHigh(n, Imm16(k));
    line("movk w11, #" + number + ", lsl #16");
    if (k < 4096) {
      a.add(d, n, Imm12(k));
      line("add w4, w11, #" + number);
      a.sub(n, d, Imm12(k));
      line("sub w11, w4, #" + number);
      a.cmp(n, Imm12(k));
      line("cmp w11, #" + number);
      a.ldr(d, {XReg(3), k * 4});
      line("ldr w4, [x3, #" + to_string(k * 4) + "]");
      a.str(d, {XReg(3), k * 4});
      line("str w4, [x3, #" + to_string(k * 4) + "]");
      a.ldr(XReg(16), {XReg(0), k * 8});
      line("ldr x16, [x0, #" + to_string(k * 8) + "]");
      a.str(XReg(16), {XReg(0), k * 8});
      line("str x16, [x0, #" + to_string(k * 8) + "]");
    }
    if (k < 32) {
      a.lsl(d, n, Imm5(k));
      line("lsl w4, w11, #" + number);
      a.lsr(d, n, Imm5(k));
      line("lsr w4, w11, #" + number);
      a.bfxil(d, n, k + 1);
      line("bfxil w4, w11, #0, #" + to_string(k + 1));
    }
    if (k <= 32) {
      a.lowBits(d, n, k);
      line(k ? "ubfx w4, w11, #0, #" + number : "mov w4, wzr");
    }
  }
  for (int k = -256; k <= 252; k += 4) {
    a.ldp(d, n, {XReg(0), k});
    line("ldp w4, w11, [x0, #" + to_string(k) + "]");
    a.stp(d, n, {XReg(0), k});
    line("stp w4, w11, [x0, #" + to_string(k) + "]");
  }
  auto result = a.finish();
  for (int delta : {-1048576, -4, 0, 4, 1048572}) {
    result.push_back(0x54000001 | branchField<19>(delta));
    line("b.ne #" + to_string(delta));
  }
  for (int delta : {-134217728, -4, 0, 4, 134217724}) {
    result.push_back(0x14000000 | branchField<26>(delta));
    line("b #" + to_string(delta));
  }
  return result;
}
int main() {
  invalid();
  std::vector<std::string> assembly, second;
  auto words = generate(assembly);
  ensure(words == generate(second) && assembly == second && words.size() == assembly.size(),
         "determinism");
  for (size_t i = 0; i < words.size(); ++i)
    std::printf("%08x\t%s\n", words[i], assembly[i].c_str());
  std::fprintf(stderr, "typed emitter: %zu instructions, %u rejections, deterministic OK\n",
               words.size(), rejects);
}
