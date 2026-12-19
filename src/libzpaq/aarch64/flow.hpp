// Reachability, def/use and observable effects for the ZPAQL virtual machine.
// Each PC is a byte offset. An immediate on one path can be an opcode on another.
#pragma once
#include "assembler.hpp"
#include <span>

namespace libzpaq::a64 {
using Program = std::span<const Byte>;
inline constexpr Word noPc = ~Word(0);
inline constexpr Word vmError = ~Word(0);
inline constexpr size_t vmLimit = 65535;  // Length field in the file format.

enum class FlowIssue {
  none,
  empty,
  programLimit,
  invalidOpcode,
  truncated,
  target,
  fallThrough,
  encodingLimit,
  encoding,
  memory,
  system,
  publication
};
struct FlowFailure {
  FlowIssue issue = FlowIssue::none;
  Word pc = noPc;
};
inline const char* describe(FlowIssue issue) {
  switch (issue) {
    case FlowIssue::none:
      return "ok";
    case FlowIssue::empty:
      return "empty";
    case FlowIssue::programLimit:
      return "program-size";
    case FlowIssue::invalidOpcode:
      return "reserved-opcode";
    case FlowIssue::truncated:
      return "truncated-operand";
    case FlowIssue::target:
      return "jump-out-of-range";
    case FlowIssue::fallThrough:
      return "missing-successor";
    case FlowIssue::encodingLimit:
      return "machine-code-limit";
    case FlowIssue::encoding:
      return "emitter";
    case FlowIssue::memory:
      return "allocation";
    case FlowIssue::system:
      return "system";
    case FlowIssue::publication:
      return "publication";
  }
  return "unknown";
}

// M[B] and M[C] may alias. R accesses carry an exact byte index in literal.
// Memory effects stay ordered even when an instruction is a register move.
enum class IndexMode : Byte { none, byB, byC, byD, byLiteral };
struct Effect {
  static constexpr Word A = 1, B = 2, C = 4, D = 8, F = 16, M = 32, H = 64, R = 128, Output = 256,
                        Error = 512;
  static constexpr Word registers = A | B | C | D | F, visible = registers | M | H | R | Output;
  Word uses = 0, defs = 0;
  IndexMode read = IndexMode::none, write = IndexMode::none;
  void operand(Word id, bool store) {
    if (id < 4)
      (store ? defs : uses) |= 1u << id;
    else if (id < 7) {
      uses |= 1u << (id - 3);
      (store ? defs : uses) |= id == 6 ? H : M;
      (store ? write : read) = id == 4 ? IndexMode::byB : id == 5 ? IndexMode::byC : IndexMode::byD;
    }
  }
};
struct Instruction {
  enum class Kind : Byte { normal, branch, jump, out, halt, trap };
  Word next = noPc, target = noPc, block = noPc;
  Word incoming = 0;
  Effect effects;
  std::uint16_t literal = 0;
  Byte op = 0, width = 0;
  Kind kind = Kind::normal;
  bool reachable = false, leader = false;
  bool conditional() const { return kind == Kind::branch; }

  void decode(Program code, Word pc) {
    using E = Effect;
    op = code[pc];
    const Word src = op % 8, dst = op / 8 % 8;
    auto& e = effects;
    if (op == 0) {
      kind = Kind::trap;
      e.uses = E::visible;
      e.defs = E::Error;
    } else if (op == 56) {
      kind = Kind::halt;
      e.uses = E::visible;
    } else if (op == 57) {
      kind = Kind::out;
      e.uses = E::visible;  // A full buffer exposes all registers to the host.
      e.defs = E::Output | E::Error;
    } else if (op == 39 || op == 47) {
      kind = Kind::branch;
      e.uses = E::F;
    } else if (op == 63 || op == 255)
      kind = Kind::jump;
    else if (op == 55) {
      e.uses = E::A;
      e.defs = E::R;
      e.write = IndexMode::byLiteral;
    } else if (op == 59 || op == 60) {
      e.uses = E::A;
      e.operand(op == 59 ? 4 : 6, false);
      e.operand(op == 59 ? 0 : 6, true);
    } else if (op < 56 && src <= 4) {
      if (src != 4) e.operand(dst, false);
      e.operand(dst, true);
      if (!src) {
        e.uses |= E::A;
        e.defs |= E::A;
      }
    } else if (op < 32 && src == 7) {
      e.uses = E::R;
      e.read = IndexMode::byLiteral;
      e.operand(dst, true);
    } else if (op >= 64 && op < 120) {
      e.operand(src, false);
      e.operand(dst, true);
    } else if (op >= 128 && op < 240) {
      e.uses = E::A;
      e.operand(src, false);
      e.defs = op >= 216 ? E::F : E::A;
    } else
      throw FlowFailure{FlowIssue::invalidOpcode, pc};

    width = op == 255 ? 3 : src == 7 ? 2 : 1;
    if (pc + width > code.size()) throw FlowFailure{FlowIssue::truncated, pc};
    if (width > 1) literal = code[pc + 1];
    if (width > 2) literal |= std::uint16_t(code[pc + 2]) << 8;
    if (kind == Kind::branch || kind == Kind::jump) {
      const int relative = literal < 128 ? literal : int(literal) - 256;
      const int dstPc = op == 255 ? int(literal) : int(pc + width) + relative;
      if (dstPc < 0 || dstPc >= int(code.size())) throw FlowFailure{FlowIssue::target, pc};
      target = Word(dstPc);
    }
    if (kind != Kind::jump && kind != Kind::trap && kind != Kind::halt) {
      next = pc + width;
      if (next >= code.size()) throw FlowFailure{FlowIssue::fallThrough, pc};
    }
  }
};
struct BasicBlock {
  Word begin, end;  // Half-open interval in order, not a byte range in the source.
};
struct FlowGraph {
  std::vector<Instruction> nodes;
  std::vector<Word> order;
  std::vector<BasicBlock> blocks;
  Word outputs = 0, edges = 0;
  explicit FlowGraph(Program code) {
    if (code.empty()) throw FlowFailure{FlowIssue::empty, 0};
    if (code.size() > vmLimit) throw FlowFailure{FlowIssue::programLimit, 0};
    nodes.resize(code.size());
    order.reserve(code.size());
    order.push_back(0);
    nodes[0].reachable = nodes[0].leader = true;
    // Reuse the final layout vector as a work queue. Every PC is enqueued once.
    auto edge = [&](Word pc, bool leader) {
      if (pc == noPc) return;
      ++edges;
      auto& n = nodes[pc];
      ++n.incoming;
      n.leader |= leader || n.incoming > 1;
      if (!n.reachable) {
        n.reachable = true;
        order.push_back(pc);
      }
    };
    for (size_t i = 0; i < order.size(); ++i) {
      Word pc = order[i];
      auto& n = nodes[pc];
      n.decode(code, pc);
      outputs += n.kind == Instruction::Kind::out;
      edge(n.next, n.kind != Instruction::Kind::normal);
      edge(n.target, true);
    }
    const size_t count = order.size();
    order.clear();
    // A block stops at the start of another block or a control/host boundary.
    // When paths enter operands, lexical adjacency need not imply fallthrough.
    for (Word start = 0; start < nodes.size(); ++start) {
      if (!nodes[start].leader) continue;
      Word begin = Word(order.size());
      for (Word pc = start;;) {
        auto& n = nodes[pc];
        check(n.reachable && n.block == noPc, Rejection::program);
        n.block = Word(blocks.size());
        order.push_back(pc);
        if (n.next == noPc || nodes[n.next].leader) break;
        pc = n.next;
      }
      blocks.push_back({begin, Word(order.size())});
    }
    check(order.size() == count, Rejection::program);
  }
  Word first(Word block) const { return order[blocks[block].begin]; }
};
}  // namespace libzpaq::a64
