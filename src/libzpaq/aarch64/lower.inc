// Included in VmCompiler. Blocks exchange live names through w4..w8. No
// transient storage survives a control edge, a continuation or a host call.
private:
void permute(ssa::State moves) {
  for (Word i = 0; i < 5; ++i)
    if (moves[i] == 4 + i) moves[i] = noPc;
  for (;;) {
    Word cycle = noPc;
    bool progress = false;
    for (Word i = 0; i < 5; ++i)
      if (moves[i] != noPc) {
        if (std::find(moves.begin(), moves.end(), i + 4) == moves.end()) {
          mov(WReg(4 + i), WReg(moves[i]));
          moves[i] = noPc;
          progress = true;
        } else
          cycle = i;
      }
    if (cycle == noPc) return;
    if (!progress) {
      mov(temp, WReg(cycle + 4));
      std::replace(moves.begin(), moves.end(), cycle + 4, temp.id());
    }
  }
}
void transfer(const ssa::Plan& plan, const ssa::Block& block, bool entering, ssa::Stats& stats) {
  ssa::State moves;
  moves.fill(noPc);
  if (entering && block.stack) openSpills();
  Word spilled = 0;
  const auto live = entering ? block.liveIn : block.liveOut;
  const auto& state = entering ? block.in : block.out;
  for (Word v = 0; v < 5; ++v)
    if (live & ssa::bit(v)) {
      Word loc = plan.values[state[v]].location;
      check(loc != noPc, Rejection::program);
      if (loc < ssa::firstSpill) {
        if (entering)
          moves[loc] = 4 + v;
        else
          moves[v] = 4 + loc;
      } else if (entering) {
        storeSpill(WReg(4 + v), v);
        ++stats.stackStores;
      } else
        spilled |= ssa::bit(v);
    }
  permute(moves);
  if (!entering) {
    for (Word v = 0; v < 5; ++v) {
      alias(v) = WReg(4 + v);
      if (spilled & ssa::bit(v)) {
        loadSpill(alias(v), v);
        ++stats.stackLoads;
      }
    }
    if (block.stack) closeSpills();
    unmasked = 0;
  }
}
void lower(const ssa::Plan& plan, const ssa::Step& s, Cond& cc, ssa::Stats& stats) {
  const auto& n = plan.graph.nodes[s.pc];
  const Word op = n.op, src = op % 8, dst = op / 8 % 8;
  unmasked = 0;
  Word next = 16;
  for (Word v = 0; v < 5; ++v)
    if (s.reads & ssa::bit(v)) {
      const auto& input = plan.values[s.before[v]];
      if (input.location < ssa::firstSpill)
        alias(v) = WReg(4 + input.location);
      else {
        check(input.location == ssa::firstSpill + v && next <= 17, Rejection::program);
        loadSpill(alias(v) = WReg(next++), v);
        ++stats.stackLoads;
      }
      if (v >= 1 && v <= 3 && plan.options.has(ssa::masks) && input.fact.known &&
          unsigned(std::bit_width(input.fact.bits)) <= (v == 3 ? hb : mb)) {
        const auto mode = v == 1 ? IndexMode::byB : v == 2 ? IndexMode::byC : IndexMode::byD;
        if (n.effects.read == mode || n.effects.write == mode) {
          unmasked |= ssa::bit(v);
          ++stats.unmasked;
        }
      }
    }
  Word spills = 0;
  for (Word v = 0; v < 5; ++v)
    if (s.writes & ssa::bit(v)) {
      const auto loc = plan.values[s.after[v]].location;
      check(loc != noPc, Rejection::program);
      if (loc >= ssa::firstSpill) spills |= ssa::bit(v);
      if (s.reads & ssa::bit(v))
        check(plan.values[s.before[v]].location == loc, Rejection::program);
      else if (loc < ssa::firstSpill)
        alias(v) = WReg(4 + loc);
      else {
        // CMP consumes both inputs before CSET defines F.
        check(next <= 17 || v == ssa::flag, Rejection::program);
        alias(v) = WReg(next <= 17 ? next++ : 16);
      }
    }
  if (s.fold) {
    const Word v = std::countr_zero(s.writes);
    Word bits = plan.values[s.after[v]].fact.bits;
    movz(alias(v), Imm16(bits & 65535));
    if (bits >> 16) movkHigh(alias(v), Imm16(bits >> 16));
  } else if (s.fused) {
    if (src == 7)
      cmp(a, Imm12(n.literal));
    else
      cmp(a, read(src));
    cc = op < 224 ? Cond::eq : op < 232 ? Cond::lo : Cond::hi;
  } else if (s.repetitions > 1) {
    auto result = read(dst);
    if (src == 1)
      add(result, result, Imm12(s.repetitions));
    else
      sub(result, result, Imm12(s.repetitions));
    if (dst >= 4) write(dst, result, true);
  } else if (plan.options.has(ssa::directLoads) && op >= 64 && op < 96 && src >= 4 && src <= 6) {
    address(src);
    if (src == 6)
      ldr(reg(dst), Indexed{h, index});
    else
      ldrb(reg(dst), {m, index});
    ++stats.loads;
  } else
    operation(op, n.literal);
  for (Word v = 0; v < 5; ++v)
    if (spills & ssa::bit(v)) {
      storeSpill(alias(v), v);
      ++stats.stackStores;
    }
}

public:
Words compile(const ssa::Plan& plan, ssa::Stats* result = nullptr) {
  using K = Instruction::Kind;
  check(mb <= 32 && hb <= 32, Rejection::program);
  const auto& graph = plan.graph;
  auto stats = plan.stats;
  liveCursor = batch && !stats.stackBlocks;
  hasOutput = graph.outputs != 0;
  std::vector<Label> labels;
  labels.reserve(plan.blocks.size());
  auto hint = [](size_t n) { return std::min(n, size_t(65536)); };
  reserve(hint(plan.steps.size() * 3 + 16), hint(plan.blocks.size() + 2 * graph.outputs),
          hint(plan.blocks.size() + 2 * graph.outputs));
  for (Word i = 0; i < plan.blocks.size(); ++i) labels.push_back(label());
  load();
  for (Word id = 0; id < plan.blocks.size(); ++id) {
    bind(labels[id]);
    const auto& block = plan.blocks[id];
    transfer(plan, block, true, stats);
    Cond cc = Cond::eq;
    for (Word j = block.begin; j < block.end; ++j) {
      const auto& step = plan.steps[j];
      if (step.keep && graph.nodes[step.pc].kind == K::normal) lower(plan, step, cc, stats);
    }
    // All transfers are non-flag-setting. NZCV from a fused CMP is live.
    transfer(plan, block, false, stats);
    const auto& tail = plan.steps[block.end - 1];
    const auto& n = graph.nodes[tail.pc];
    switch (n.kind) {
      case K::normal:
        break;
      case K::branch: {
        auto to = labels[graph.nodes[n.target].block];
        if (tail.fused)
          Assembler::b(n.op == 39 ? cc : inverse(cc), to);
        else if (n.op == 39)
          cbnz(f, to);
        else
          cbz(f, to);
        break;
      }
      case K::jump:
        Assembler::b(labels[graph.nodes[n.target].block]);
        break;
      case K::out:
        out(tail.pc + 1);
        break;
      case K::halt:
        halt(tail.pc + 1, labels[0]);
        break;
      case K::trap:
        save(tail.pc + 1);
        mvn(WReg(0), wzr);
        ret();
        break;
    }
    // A grouped step starts at tail.pc, but its last source instruction
    // carries the actual outgoing edge. Its first next may point back here.
    const auto next = graph.nodes[graph.order[graph.blocks[id].end - 1]].next;
    if (next != noPc && graph.nodes[next].block != id + 1)
      Assembler::b(labels[graph.nodes[next].block]);
  }
  if (result) *result = stats;
  return finish();
}
