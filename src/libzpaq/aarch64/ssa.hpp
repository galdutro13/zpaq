// Block arguments act as phi nodes. Each assignment creates a new value.
// Memory operations remain in program order. The compiler never reads model data.
#pragma once
#include "flow.hpp"
#include <algorithm>
#include <array>

namespace libzpaq::a64 {
namespace ssa {
enum Pass : Word {
  constants = 1,
  masks = 2,
  eliminate = 4,
  coalesce = 8,
  compareBranch = 16,
  directLoads = 32,
  runs = 64,
  all = 127
};
struct Options {
  Word passes = all;
  unsigned registers = 5;  // The reduced budgets are also used to test spilling.
  bool has(Pass pass) const { return (passes & pass) != 0; }
};
struct Stats {
  Word names = 0, phis = 0, folded = 0, unmasked = 0, dead = 0, copies = 0, fused = 0, loads = 0,
       grouped = 0;
  Word spills = 0, stackStores = 0, stackLoads = 0, stackBlocks = 0;
};
using State = std::array<Word, 5>;
static constexpr Word flag = 4;
static constexpr Word firstSpill = 5;
static constexpr Word bit(Word reg) {
  return Word(1) << reg;
}
struct Fact {
  // Bottom until a predecessor supplies information, then either a constant
  // or an upper bound on the bits that could be one. Joins only widen.
  Word bits = 0;
  bool known = false, exact = false;
  static Fact literal(Word n) { return {n, true, true}; }
  static Fact range(Word mask = ~Word(0)) { return {mask, true, mask == 0}; }
  bool join(Fact other) {
    if (!other.known) return false;
    if (!known) {
      *this = other;
      return true;
    }
    const auto next = bits | other.bits;
    const bool fixed = exact && other.exact && bits == other.bits;
    if (bits == next && fixed == exact) return false;
    bits = next;
    exact = fixed;
    return true;
  }
};
struct Value {
  Word block, producer, reg;
  Word users = 0, last = 0, location = noPc;
  Fact fact{};
};
struct Step {
  Word pc;
  State before, after;
  Word reads, writes;
  Word repetitions = 1;
  bool keep = false, fold = false, fused = false;
};
struct Block {
  State in{}, out{};
  Word begin = 0, end = 0, liveIn = 0, liveOut = 0;
  bool stack = false;
  std::vector<Word> predecessors;
};

class Plan {
  using K = Instruction::Kind;
  static constexpr Word regs = Effect::registers;
  Word create(Word block, Word producer, Word reg) {
    values.push_back(Value{block, producer, reg});
    return Word(values.size() - 1);
  }
  static bool repeatable(Byte op) { return op < 56 && (op % 8 == 1 || op % 8 == 2); }
  template <class F>
  void successors(Word id, F visit) const {
    const auto& b = graph.blocks[id];
    const auto& last = graph.nodes[graph.order[b.end - 1]];
    if (last.next != noPc) visit(graph.nodes[last.next].block);
    if (last.target != noPc) visit(graph.nodes[last.target].block);
  }
  void rename() {
    blocks.resize(graph.blocks.size());
    steps.reserve(graph.order.size());
    values.reserve(graph.blocks.size() * 5 + graph.order.size());
    for (Word id = 0; id < blocks.size(); ++id) {
      auto& block = blocks[id];
      const auto layout = graph.blocks[id];
      for (Word r = 0; r < 5; ++r) block.in[r] = create(id, noPc, r);
      auto current = block.in;
      block.begin = Word(steps.size());
      for (Word j = layout.begin; j < layout.end;) {
        auto pc = graph.order[j];
        auto& n = graph.nodes[pc];
        Step step{pc, current, current, n.effects.uses & regs, n.effects.defs & regs};
        if (options.has(runs) && repeatable(n.op)) {
          while (j + step.repetitions < layout.end && step.repetitions < 4095) {
            const Word following = graph.order[j + step.repetitions];
            if (following != pc + step.repetitions || graph.nodes[following].op != n.op ||
                graph.nodes[following].leader)
              break;
            ++step.repetitions;
          }
          stats.grouped += step.repetitions - 1;
        }
        for (Word r = 0; r < 5; ++r)
          if (step.writes & bit(r)) current[r] = step.after[r] = create(id, Word(steps.size()), r);
        steps.push_back(step);
        j += step.repetitions;
      }
      block.end = Word(steps.size());
      block.out = current;
      successors(id, [&](Word to) { blocks[to].predecessors.push_back(id); });
    }
    stats.names = Word(values.size());
    for (Word i = 0; i < blocks.size(); ++i)
      if (blocks[i].predecessors.size() + (i == 0) > 1) stats.phis += 5;
  }

  Fact evaluate(const Step& s, Word r) const {
    const auto& n = graph.nodes[s.pc];
    const Word op = n.op, src = op % 8, dst = op / 8 % 8;
    auto read = [&](Word reg) {
      if (reg < 4) return values[s.before[reg]].fact;
      if (reg == 7) return Fact::literal(n.literal);
      return Fact::range(reg == 6 ? ~Word(0) : 255);
    };
    Fact a = read(0);
    if (op == 59) return Fact::range();
    if (op < 56) {
      if (src == 4) return Fact::literal(0);
      if (src == 7) return Fact::range();
      auto d = read(dst);
      if (!src) {
        if (r != 0) return a;
        if (dst >= 4 && dst <= 5) return Fact::range((a.bits & 0xffffff00u) | 255u);
        return d;
      }
      if (!d.exact) return Fact::range();
      return Fact::literal(src == 1   ? d.bits + s.repetitions
                           : src == 2 ? d.bits - s.repetitions
                                      : ~d.bits);
    }
    if (op >= 64 && op < 120) return read(src);
    auto b = read(src);
    const Word x = a.bits, y = b.bits;
    if (a.exact && b.exact) {
      switch (op / 8) {
        case 16:
          return Fact::literal(x + y);
        case 17:
          return Fact::literal(x - y);
        case 18:
          return Fact::literal(x * y);
        case 19:
          return Fact::literal(y ? x / y : 0);
        case 20:
          return Fact::literal(y ? x % y : 0);
        case 21:
          return Fact::literal(x & y);
        case 22:
          return Fact::literal(x & ~y);
        case 23:
          return Fact::literal(x | y);
        case 24:
          return Fact::literal(x ^ y);
        case 25:
          return Fact::literal(x << (y & 31));
        case 26:
          return Fact::literal(x >> (y & 31));
        case 27:
          return Fact::literal(x == y);
        case 28:
          return Fact::literal(x < y);
        case 29:
          return Fact::literal(x > y);
      }
    }
    if (op >= 216) return Fact::range(1);
    if (op / 8 == 21) return Fact::range(x & y);
    if (op / 8 == 22) return Fact::range(b.exact ? x & ~y : x);
    if (op / 8 == 23 || op / 8 == 24) return Fact::range(x | y);
    if (op / 8 == 25 && b.exact) return Fact::range(x << (y & 31));
    if (op / 8 == 26 && b.exact) return Fact::range(x >> (y & 31));
    return Fact::range();
  }

  void propagate() {
    for (Word r = 0; r < 5; ++r) values[blocks.front().in[r]].fact = Fact::range();
    std::vector<Word> pending{0};
    std::vector<Byte> queued(blocks.size());
    while (!pending.empty()) {
      const Word id = pending.back();
      pending.pop_back();
      queued[id] = 0;
      const auto& b = blocks[id];
      for (Word i = b.begin; i < b.end; ++i) {
        const auto& s = steps[i];
        for (Word r = 0; r < 5; ++r)
          if (s.writes & bit(r)) values[s.after[r]].fact.join(evaluate(s, r));
      }
      successors(id, [&](Word to) {
        bool changed = false;
        for (Word r = 0; r < 5; ++r)
          changed |= values[blocks[to].in[r]].fact.join(values[b.out[r]].fact);
        if (changed && !queued[to]) {
          pending.push_back(to);
          queued[to] = 1;
        }
      });
    }
    if (!options.has(constants)) return;
    for (auto& s : steps) {
      if (!std::has_single_bit(s.writes) || (graph.nodes[s.pc].effects.defs & ~regs)) continue;
      const Word r = std::countr_zero(s.writes);
      if (values[s.after[r]].fact.exact) {
        s.fold = true;
        s.reads = 0;
        ++stats.folded;
      }
    }
  }

  void liveness() {
    std::vector<Word> pending;
    auto use = [&](Word v) {
      if (++values[v].users == 1) pending.push_back(v);
    };
    auto keep = [&](Step& s) {
      if (s.keep) return;
      s.keep = true;
      for (Word r = 0; r < 5; ++r)
        if (s.reads & bit(r)) use(s.before[r]);
    };
    for (auto& s : steps) {
      const auto& n = graph.nodes[s.pc];
      if (!options.has(eliminate) || n.kind != K::normal || (n.effects.defs & ~regs)) keep(s);
    }
    while (!pending.empty()) {
      auto& def = values[pending.back()];
      pending.pop_back();
      if (def.producer != noPc)
        keep(steps[def.producer]);
      else {
        auto& b = blocks[def.block];
        b.liveIn |= bit(def.reg);
        for (auto from : b.predecessors) {
          blocks[from].liveOut |= bit(def.reg);
          use(blocks[from].out[def.reg]);
        }
      }
    }
    for (auto& s : steps)
      if (!s.keep) ++stats.dead;
    // A use through even one live phi, OUT, trap or HALT prevents elision.
    for (auto& b : blocks) {
      auto& tail = steps[b.end - 1];
      auto& last = graph.nodes[tail.pc];
      if (options.has(compareBranch) && last.conditional() && b.end - b.begin >= 2 &&
          last.incoming == 1 && !last.leader) {
        auto& cmp = steps[b.end - 2];
        const auto& test = graph.nodes[cmp.pc];
        if (test.op >= 216 && test.op < 240 && test.next == tail.pc && !cmp.fold && cmp.keep &&
            values[cmp.after[flag]].users == 1 && !(b.liveOut & Effect::F)) {
          cmp.fused = tail.fused = true;
          cmp.writes &= ~Effect::F;
          tail.reads &= ~Effect::F;
          ++stats.fused;
        }
      }
      if (last.kind != K::normal) b.liveOut |= tail.reads;
    }
  }

  void allocate() {
    // A linear scan within each block. A memory home is needed only under
    // artificial pressure: each of the five registers has one fixed stack slot.
    for (auto& b : blocks) {
      for (Word i = b.begin; i < b.end; ++i) {
        auto& s = steps[i];
        if (!s.keep) continue;
        for (Word r = 0; r < 5; ++r) {
          if (s.reads & bit(r)) values[s.before[r]].last = i;
          if (s.writes & bit(r)) values[s.after[r]].last = i;
        }
      }
      for (Word r = 0; r < 5; ++r)
        if (b.liveOut & bit(r)) values[b.out[r]].last = b.end;

      State active;
      active.fill(noPc);
      auto assign = [&](Word name, Word hint, bool tied = false) {
        auto& v = values[name];
        Word slot = hint;
        if (!tied && (slot >= options.registers || active[slot] != noPc)) {
          slot = 0;
          while (slot < options.registers && active[slot] != noPc) ++slot;
          if (slot == options.registers) slot = firstSpill + v.reg;
        }
        if (slot >= firstSpill) {
          check(slot == firstSpill + v.reg, Rejection::program);
          b.stack = true;
          ++stats.spills;
        } else {
          check(slot < options.registers && active[slot] == noPc, Rejection::program);
          active[slot] = name;
        }
        v.location = slot;
      };
      for (Word r = 0; r < 5; ++r)
        if (b.liveIn & bit(r)) assign(b.in[r], r);
      for (Word i = b.begin; i < b.end; ++i) {
        auto& s = steps[i];
        if (!s.keep) continue;
        for (auto& v : active)
          if (v != noPc && values[v].last <= i) v = noPc;
        const Word op = graph.nodes[s.pc].op, src = op % 8;
        for (Word r = 0; r < 5; ++r)
          if (s.writes & bit(r)) {
            const bool tied = s.reads & bit(r);
            Word hint = tied ? values[s.before[r]].location : r;
            if (options.has(coalesce) && !s.fold && !tied && op >= 64 && op < 96 && src < 4) {
              auto& input = values[s.before[src]];
              if (input.last == i && input.location < firstSpill) {
                hint = input.location;
                ++stats.copies;
              }
            }
            assign(s.after[r], hint, tied);
          }
      }
      stats.stackBlocks += b.stack;
    }
  }

 public:
  const FlowGraph& graph;
  Options options;
  Stats stats;
  std::vector<Block> blocks;
  std::vector<Value> values;
  std::vector<Step> steps;
  explicit Plan(const FlowGraph& g, Options opt = {}) : graph(g), options(opt) {
    check(!g.blocks.empty() && options.registers >= 1 && options.registers <= 5 &&
              !(options.passes & ~Word(all)),
          Rejection::program);
    rename();
    if (options.has(constants) || options.has(masks)) propagate();
    liveness();
    allocate();
  }
  Plan(FlowGraph&&, Options = {}) = delete;
};
}  // namespace ssa
}  // namespace libzpaq::a64
