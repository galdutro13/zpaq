// Direct translation of the ZPAQL instruction set. Integer state is modulo 2^32.
#pragma once
#include "options.hpp"
#include "cache.hpp"
#include "ssa.hpp"
#include "lazy.hpp"
#include <algorithm>
#include <system_error>

namespace libzpaq::a64 {
struct VmFrame {
  Word a, b, c, d, f, pos;
  Byte* output;
  Word capacity, pc;
  const Byte* next = nullptr;
  Word remaining = 0;
};
static_assert(offsetof(VmFrame, b) == 4 && offsetof(VmFrame, c) == 8 &&
              offsetof(VmFrame, d) == 12 && offsetof(VmFrame, f) == 16 &&
              offsetof(VmFrame, pos) == 20 && offsetof(VmFrame, output) == 24 &&
              offsetof(VmFrame, capacity) == 32 && offsetof(VmFrame, pc) == 36 &&
              offsetof(VmFrame, next) == 40 && offsetof(VmFrame, remaining) == 48);
using VmFunction = Word (*)(VmFrame*, Byte*, Word*, Word*);
inline constexpr size_t directLimit = 4096;

// x0 frame, x1 M, x2 H, x3 R, w4..8 A..D and F, w9..11 scratch.
// Results and buffered output are committed at HALT and before every host call.
class VmCompiler : private Assembler {
  static constexpr XReg frame{0}, m{1}, h{2}, r{3}, output{13};
  WReg a{4}, bReg{5}, c{6}, d{7}, f{8}, index{10};
  static constexpr WReg value{9}, temp{11}, factor{12}, pos{14}, limit{15};
  Word unmasked = 0;
  const unsigned mb, hb;
  bool hasOutput = false;
  // SSA spills may use x16/x17 inside blocks. Keep the cursor in the frame
  // in that case and use both registers only at HALT.
  const bool batch;
  bool liveCursor;
  static constexpr WReg remaining{16};
  static constexpr XReg cursor{17};

  void loadCursor() {
    ldr(cursor, {frame, 40});
    ldr(remaining, {frame, 48});
  }
  void storeCursor() {
    str(cursor, {frame, 40});
    str(remaining, {frame, 48});
  }

  WReg& alias(Word name) {
    check(name < 5, Rejection::program);
    return name == 0 ? a : name == 1 ? bReg : name == 2 ? c : name == 3 ? d : f;
  }
  WReg reg(Word operand) {
    check(operand < 4, Rejection::program);
    return alias(operand);
  }
  void address(Word operand) {
    check(operand >= 4 && operand <= 6, Rejection::program);
    if (unmasked & ssa::bit(operand - 3)) {
      index = reg(operand - 3);
    } else {
      index = WReg(10);
      lowBits(index, reg(operand - 3), operand == 6 ? hb : mb);
    }
  }
  WReg read(Word operand, Word literal = 0) {
    if (operand < 4) return reg(operand);
    if (operand == 7)
      movz(value, Imm16(literal));
    else {
      address(operand);
      if (operand == 6)
        ldr(value, Indexed{h, index});
      else
        ldrb(value, {m, index});
    }
    return value;
  }
  void write(Word dst, WReg source, bool reuseIndex = false) {
    if (dst < 4) {
      if (reg(dst) != source) mov(reg(dst), source);
    } else {
      if (!reuseIndex) address(dst);
      if (dst == 6)
        str(source, Indexed{h, index});
      else
        strb(source, {m, index});
    }
  }
  void load() {
    ldp(a, bReg, {frame, 0});
    ldp(c, d, {frame, 8});
    ldp(f, pos, {frame, 16});
    movz(factor, Imm16(773));
    if (liveCursor) loadCursor();
    if (hasOutput) {
      ldr(output, {frame, 24});
      ldr(limit, {frame, 32});
    }
  }
  void save(Word next) {
    stp(a, bReg, {frame, 0});
    stp(c, d, {frame, 8});
    stp(f, pos, {frame, 16});
    movz(value, Imm16(next));
    str(value, {frame, 36});
    if (liveCursor) storeCursor();
  }
  void halt(Word next, Label entry) {
    if (batch) {
      auto done = label();
      if (!liveCursor) loadCursor();
      cbz(remaining, done);
      nextByte(a, cursor);
      sub(remaining, remaining, Imm12(1));
      if (!liveCursor) storeCursor();
      Assembler::b(entry);
      bind(done);
    }
    save(next);
    mov(WReg(0), wzr);
    ret();
  }
  void out(Word next) {
    check(hasOutput, Rejection::program);
    strb(a, {output, pos});
    add(pos, pos, Imm12(1));
    cmp(pos, limit);
    auto proceed = label(), resume = label();
    Assembler::b(Cond::ne, proceed);
    save(next);
    wordIndex(WReg(0), resume);
    ret();
    bind(resume);
    load();
    bind(proceed);
  }

  void arithmetic(Word op, Word literal) {
    const Word source = op % 8;
    if (op == 135) {
      add(a, a, Imm12(literal));
      return;
    }
    if (op == 143) {
      sub(a, a, Imm12(literal));
      return;
    }
    if (op == 207 || op == 215) {
      const Imm5 shift(literal & 31);
      if (shift.get()) {
        if (op == 207)
          lsl(a, a, shift);
        else
          lsr(a, a, shift);
      }
      return;
    }
    if (op == 175 && std::has_single_bit(literal + 1)) {
      lowBits(a, a, std::bit_width(literal));
      return;
    }
    if (op >= 216) {
      if (source == 7)
        cmp(a, Imm12(literal));
      else
        cmp(a, read(source));
      cset(f, op < 224 ? Cond::eq : op < 232 ? Cond::lo : Cond::hi);
      return;
    }
    WReg n = read(source, literal);
    switch (op / 8) {
      case 16:
        add(a, a, n);
        break;
      case 17:
        sub(a, a, n);
        break;
      case 18:
        mul(a, a, n);
        break;
      case 19:
        udiv(a, a, n);
        break;  // A64 defines an unsigned quotient of zero for divisor zero.
      case 20:
        udiv(temp, a, n);
        msub(temp, temp, n, a);
        cmp(n, Imm12(0));
        csel(a, temp, wzr, Cond::ne);
        break;
      case 21:
        bitAnd(a, a, n);
        break;
      case 22:
        bic(a, a, n);
        break;
      case 23:
        orr(a, a, n);
        break;
      case 24:
        eor(a, a, n);
        break;
      case 25:
        lsl(a, a, n);
        break;
      case 26:
        lsr(a, a, n);
        break;
      default:
        throw Rejection::program;
    }
  }

  void operation(Word op, Word literal) {
    const Word src = op % 8, dst = op / 8 % 8;
    if (op == 55)
      str(a, {r, 4 * literal});
    else if (op == 59 || op == 60) {
      read(op == 59 ? 4 : 6);
      add(value, value, a);
      add(value, value, Imm12(512));
      mul(op == 59 ? a : value, value, factor);
      if (op == 60) write(6, value, true);
    } else if (op < 56 && op && !src) {
      mov(temp, read(dst));
      write(dst, a, true);
      // Swapping with a byte leaves A's high 24 bits unchanged.
      if (dst == 4 || dst == 5)
        bfxil(a, temp, 8);
      else
        mov(a, temp);
    } else if (op < 56 && src >= 1 && src <= 3) {
      auto result = read(dst);
      if (src == 1)
        add(result, result, Imm12(1));
      else if (src == 2)
        sub(result, result, Imm12(1));
      else
        mvn(result, result);
      if (dst >= 4) write(dst, result, true);
    } else if (op < 56 && src == 4)
      write(dst, wzr);
    else if (op < 32 && src == 7)
      ldr(reg(dst), {r, 4 * literal});
    else if (op >= 64 && op < 120) {
      if (dst == src) return;
      if (dst < 4 && src == 7)
        movz(reg(dst), Imm16(literal));
      else
        write(dst, read(src, literal));
    } else if (op >= 128 && op < 240)
      arithmetic(op, literal);
    else
      throw Rejection::program;
  }

 public:
#include "lower.inc"
  VmCompiler(unsigned memoryBits, unsigned hashBits, bool multiple = false)
      : mb(memoryBits), hb(hashBits), batch(multiple), liveCursor(multiple) {}
  // Earlier linear compiler retained solely for differential tests and timing.
  Words direct(Program program) {
    check(program.size() >= 2 && program.size() <= directLimit && mb <= 32 && hb <= 32 &&
              program.back() == 0,
          Rejection::program);
    const Word length = Word(program.size() - 1);
    hasOutput = std::find(program.begin(), program.end(), 57) != program.end();
    reserve(length * 3 + 16, length + 4, length / 8);
    std::vector<Label> labels;
    labels.reserve(length);
    for (Word i = 0; i < length; ++i) labels.push_back(label());
    load();
    bool hasHalt = false, terminal = false;
    for (Word pc = 0; pc < length;) {
      bind(labels[pc]);
      Word op = program[pc++], literal = 0;
      if (op % 8 == 7) {
        check(pc < length, Rejection::program);
        literal = program[pc++];
        if (op == 255) {
          check(pc < length, Rejection::program);
          literal |= Word(program[pc++]) << 8;
        }
      }
      terminal = op == 56 || op == 63 || op == 255;
      if (op == 56) {
        hasHalt = true;
        halt(pc, labels[0]);
      } else if (op == 57)
        out(pc);
      else if (op == 39 || op == 47 || op == 63 || op == 255) {
        int dst = op == 255 ? int(literal) : int(pc) + int(std::int8_t(literal));
        check(dst >= 0 && dst < int(length), Rejection::program);
        if (op == 39)
          cbnz(f, labels[dst]);
        else if (op == 47)
          cbz(f, labels[dst]);
        else
          Assembler::b(labels[dst]);
      } else
        operation(op, literal);
    }
    check(hasHalt && terminal, Rejection::program);
    return finish();
  }

  Words compile(const FlowGraph& graph) {
    check(mb <= 32 && hb <= 32, Rejection::program);
    hasOutput = graph.outputs != 0;
    auto hint = [](size_t n) { return std::min(n, size_t(65536)); };
    reserve(hint(graph.order.size() * 3 + 16), hint(graph.blocks.size() + 2 * graph.outputs),
            hint(graph.blocks.size() + 2 * graph.outputs));
    std::vector<Label> labels;
    labels.reserve(graph.blocks.size());
    for (Word i = 0; i < graph.blocks.size(); ++i) labels.push_back(label());
    load();
    for (Word i = 0; i < graph.blocks.size(); ++i) {
      bind(labels[i]);
      const auto block = graph.blocks[i];
      for (Word j = block.begin; j < block.end; ++j) {
        const Word pc = graph.order[j];
        const auto& n = graph.nodes[pc];
        using K = Instruction::Kind;
        switch (n.kind) {
          case K::normal:
            operation(n.op, n.literal);
            break;
          case K::branch:
            if (n.op == 39)
              cbnz(f, labels[graph.nodes[n.target].block]);
            else
              cbz(f, labels[graph.nodes[n.target].block]);
            break;
          case K::jump:
            Assembler::b(labels[graph.nodes[n.target].block]);
            break;
          case K::out:
            out(pc + 1);
            break;
          case K::halt:
            halt(pc + 1, labels[0]);
            break;
          case K::trap:
            save(pc + 1);
            mvn(WReg(0), wzr);
            ret();
            break;
        }
      }
      const auto next = graph.nodes[graph.order[block.end - 1]].next;
      if (next != noPc && graph.nodes[next].block != i + 1)
        Assembler::b(labels[graph.nodes[next].block]);
    }
    return finish();
  }
  Words compile(Program code) { return compile(FlowGraph(code)); }
};

// The graph emitter is always available. A failed optimization is retried
// before publication, with no input consumed and no VM state changed.
inline Words buildVm(const FlowGraph& graph, unsigned mb, unsigned hb, int passes,
                     unsigned registers = 5, bool batch = false) {
  constexpr size_t ssaLimit = 8192;
  const bool automatic = passes == -2;
  if (passes != -1 && graph.order.size() <= ssaLimit && (!automatic || graph.order.size() >= 32)) {
    try {
      const ssa::Plan plan(graph, {automatic ? Word(ssa::all) : Word(passes), registers});
      // Require several removable branches, runs or known index masks.
      // An isolated CMP+JT/JF was slower on short LZ bytecode.
      if (!automatic || plan.stats.fused >= 3 || plan.stats.grouped >= 8 ||
          (!graph.outputs && graph.order.size() >= 48))
        return VmCompiler(mb, hb, batch).compile(plan);
    } catch (Rejection why) {
      if (why != Rejection::capacity) throw;
    }
  }
  return VmCompiler(mb, hb, batch).compile(graph);
}
#ifdef ZPAQ_A64_VM_PASSES
inline constexpr int vmPasses = ZPAQ_A64_VM_PASSES;
#else
inline constexpr int vmPasses = -2;
#endif
#ifdef ZPAQ_A64_VM_REGISTERS
inline constexpr unsigned vmRegisters = ZPAQ_A64_VM_REGISTERS;
#else
inline constexpr unsigned vmRegisters = 5;
#endif
static_assert(vmPasses >= -2 && vmPasses <= int(ssa::all) && vmRegisters >= 1 && vmRegisters <= 5);
inline Target vmTarget(unsigned mb, unsigned hb, bool post, int passes = vmPasses) noexcept {
#ifdef ZPAQ_A64_NO_BATCH
  constexpr bool batch = false;
#else
  const bool batch = post;
#endif
  const auto kind = batch ? EntryKind::batch : post ? EntryKind::postprocessor : EntryKind::context;
  Target target{kind, mb, hb, Word(passes), vmRegisters};
  if (batch) target.abi = 2;
  return target;
}
inline Image compileVm(Program code, unsigned mb, unsigned hb, FlowFailure* why = nullptr,
                       bool post = false, CacheReport* report = nullptr,
                       int passes = vmPasses) noexcept {
  FlowFailure failure;
  try {
    auto target = vmTarget(mb, hb, post, passes);
    const bool batch = target.entry == EntryKind::batch;
    Image result = bindCode(
        {target, code, {}},
        [&](int&) {
#ifndef ZPAQ_A64_NO_LAZY
          if (batch && passes == -2 && LazyCompiler::matches(code) && hb <= 32)
            return LazyCompiler(mb).compile();
#endif
          return buildVm(FlowGraph(code), mb, hb, passes, vmRegisters, batch);
        },
        report);
    if (result) return result;
    failure.issue = FlowIssue::publication;
  } catch (FlowFailure issue) {
    failure = issue;
  } catch (Rejection issue) {
    failure.issue = issue == Rejection::capacity ? FlowIssue::encodingLimit : FlowIssue::encoding;
  } catch (const std::bad_alloc&) {
    failure.issue = FlowIssue::memory;
  } catch (const std::system_error&) {
    failure.issue = FlowIssue::system;
  }
  if (why) *why = failure;
  return {};
}
}  // namespace libzpaq::a64
