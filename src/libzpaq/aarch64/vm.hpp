// Direct translation of the ZPAQL instruction set. Integer state is modulo 2^32.
#pragma once
#include "runtime.hpp"
#include "flow.hpp"
#include <algorithm>
#include <system_error>

namespace libzpaq::a64 {
struct VmFrame {
  Word a, b, c, d, f, pos;
  Byte* output;
  Word capacity, pc;
};
static_assert(offsetof(VmFrame, b) == 4 && offsetof(VmFrame, c) == 8 &&
              offsetof(VmFrame, d) == 12 && offsetof(VmFrame, f) == 16 &&
              offsetof(VmFrame, pos) == 20 && offsetof(VmFrame, output) == 24 &&
              offsetof(VmFrame, capacity) == 32 && offsetof(VmFrame, pc) == 36);
using VmFunction = Word (*)(VmFrame*, Byte*, Word*, Word*);
inline constexpr size_t directLimit = 4096;

// x0 frame, x1 M, x2 H, x3 R, w4..8 A..D and F, w9..11 scratch.
// Results and buffered output are committed at HALT and before every host call.
class VmCompiler : private Assembler {
  static constexpr XReg frame{0}, m{1}, h{2}, r{3}, output{13};
  static constexpr WReg a{4}, bReg{5}, c{6}, d{7}, f{8}, value{9}, index{10}, temp{11}, factor{12},
      pos{14}, limit{15};
  const unsigned mb, hb;
  bool hasOutput = false;

  static WReg reg(Word operand) {
    check(operand < 4, Rejection::program);
    return WReg(operand + 4);
  }
  void address(Word operand) {
    check(operand >= 4 && operand <= 6, Rejection::program);
    lowBits(index, reg(operand - 3), operand == 6 ? hb : mb);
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
  }
  void halt(Word next) {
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
  VmCompiler(unsigned memoryBits, unsigned hashBits) : mb(memoryBits), hb(hashBits) {}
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
        halt(pc);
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
            halt(pc + 1);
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

inline Image compileVm(Program code, unsigned mb, unsigned hb,
                       FlowFailure* why = nullptr) noexcept {
  FlowFailure failure;
  try {
    auto words = VmCompiler(mb, hb).compile(code);
    Image result = arena().publish(words);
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
