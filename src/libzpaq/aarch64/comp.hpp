// Emit position-independent predictor and training entry points from validated COMP.
// The header is immutable during compilation. All live pointers are call arguments.
#pragma once
#include "options.hpp"
#include "model.hpp"
#include "pairs.hpp"
#include "cache.hpp"
#include "fragments.hpp"
#include <system_error>
#include <sys/sysctl.h>

namespace libzpaq::a64 {
static_assert(sizeof(Component) == 112 && alignof(Component) == 8 &&
              std::is_standard_layout_v<Component> && offsetof(Component, limit) == 0 &&
              offsetof(Component, cxt) == 8 && offsetof(Component, a) == 16 &&
              offsetof(Component, b) == 24 && offsetof(Component, c) == 32 &&
              offsetof(Component, cm) == 40 && offsetof(Component, ht) == 64 &&
              offsetof(Component, a16) == 88);
static_assert(std::is_same_v<U32, Word> && std::is_same_v<U8, Byte> &&
              std::is_standard_layout_v<Array<Word>> &&
              std::is_standard_layout_v<Array<Byte>> && std::is_standard_layout_v<Array<U16>> &&
              sizeof(int) == 4 && sizeof(short) == 2);
using Prediction = int (*)(Component*, int*, Word*, int, int, U16*, short*, int*);
using Training = void (*)(Component*, int*, Word*, int, int, U16*, Byte*, int*);

inline bool hasCssc() noexcept {
#ifdef ZPAQ_A64_NO_CSSC
  return false;
#else
  static const bool supported = [] {
    int found = 0;
    size_t length = sizeof(found);
    return sysctlbyname("hw.optional.arm.FEAT_CSSC", &found, &length, nullptr, 0) == 0 &&
           length == sizeof(found) && found != 0;
  }();
  return supported;
#endif
}
// The low two bits of a bound predictor's aligned update offset advertise
// the presence of the byte entries. A rejected extension is tried only once.
inline constexpr int noExtension = 1 << 30;
inline constexpr int updateMask = trainingMask;
static_assert(!(pairMask & (noExtension | compact)));
inline constexpr int encodeOffset = 4, decodeOffset = 8;
inline constexpr Word earlyIcm = 1, earlyIsse = 2;
struct RangeFrame {
  Byte* ns;
  int* dt;
  Word low, high, current;
  Byte* next;
  Word prefix = 1, history = 1;
  // Complete M/H/R for a paired program, or a read-only H and
  // next symbol for ordinary encoder hints. The forms are disjoint.
  struct HashState {
    Byte* m;
    Word* h;
    Word c, mask;
    Word* r;
  } hash{};
};
static_assert(offsetof(RangeFrame, dt) == 8 && offsetof(RangeFrame, low) == 16 &&
              offsetof(RangeFrame, high) == 20 && offsetof(RangeFrame, current) == 24 &&
              offsetof(RangeFrame, next) == 32 && offsetof(RangeFrame, prefix) == 40 &&
              offsetof(RangeFrame, history) == 44);
static_assert(offsetof(RangeFrame, hash) == 48 && offsetof(RangeFrame::HashState, h) == 8 &&
              offsetof(RangeFrame::HashState, c) == 16 &&
              offsetof(RangeFrame::HashState, mask) == 20 &&
              offsetof(RangeFrame::HashState, r) == 24);
using ByteFunction = int (*)(Component*, int*, Word*, RangeFrame*, Byte*, U16*, short*, int*);
enum class MixKernel { scalar, neon, dual, automatic };
struct ModelOptions {
  Word fusion = 0, early = 0;
  PairProgram program = PairProgram::none;
  constexpr bool valid() const noexcept {
    return fusion <= 3 && early <= 3 && history <= 3 &&
           Word(mix) <= Word(MixKernel::automatic) &&
           (program == PairProgram::none ||
            (fusion && pair && (program == PairProgram::order || program == PairProgram::lz)));
  }
#ifdef ZPAQ_A64_DUO
  bool pair = bool(ZPAQ_A64_DUO);
#else
  bool pair = true;
#endif
#ifdef ZPAQ_A64_DEC_BRANCH
  bool branchDecode = bool(ZPAQ_A64_DEC_BRANCH);
#else
  bool branchDecode = true;
#endif
#ifdef ZPAQ_A64_HISTORY
  Word history = ZPAQ_A64_HISTORY;
#elif defined(ZPAQ_A64_NO_CARRY)
  Word history = 0;
#else
  Word history = 2;
#endif
#ifdef ZPAQ_A64_MIX_SCALAR
  MixKernel mix = MixKernel::scalar;
#elif defined(ZPAQ_A64_MIX_NEON)
  MixKernel mix = MixKernel::neon;
#elif defined(ZPAQ_A64_MIX_DUAL)
  MixKernel mix = MixKernel::dual;
#else
  MixKernel mix = MixKernel::automatic;
#endif
#ifdef ZPAQ_A64_MIX_CSSC
  bool cssc = true;
#else
  bool cssc = false;
#endif
#ifdef ZPAQ_A64_MIX_OVERLAP
  bool vectorTail = true;
#else
  bool vectorTail = false;
#endif
#ifdef ZPAQ_A64_TRAIN_IMM
  bool immediate = true;
#else
  bool immediate = false;
#endif
};

class ModelCompiler final : private Fragments {
  ModelOptions options;
  // The bit entries have no local frame. The byte entries choose one
  // prologue for their entire lifetime, including the corruption exit.
  bool cachedRow() const {
    return rowStack && i < 26;
  }
  void hist() {
    if (cachedRow())
      readHistoryRow();
    else
      Fragments::hist();
  }
  void updateHist() {
    if (cachedRow())
      trainHistoryRow();
    else
      Fragments::updateHist();
  }
  void knownHistory() {
    if (cachedRow())
      knownRow();
    else
      Fragments::knownHistory();
  }

  // Compute only addresses derived from the header and a possible
  // prefix. These predicates run during compilation. Each hint stays
  // inside its own validated table even for the highest possible row.
  enum class Hint { none, sse, mix, history };
  static Hint hintFor(const Byte* p) {
#if !defined(ZPAQ_A64_NO_HINTS)
#ifndef ZPAQ_A64_NO_SSE_HINT
    if (*p == SSE && p[1] >= 10)
      return Hint::sse;
#endif
#ifndef ZPAQ_A64_NO_MIX_HINT
    if (*p == MIX && p[1] >= 9)
      return Hint::mix;
#endif
#ifndef ZPAQ_A64_NO_HISTORY_HINT
    if ((*p == ICM || *p == ISSE) && p[1] >= 10)
      return Hint::history;
#endif
#endif
    (void)p;
    return Hint::none;
  }
  void hintRows(ModelBytes model, const ModelPlan& layout, bool decode, Label bitLoop) {
    bool tables = false, buckets = false;
    if (layout.count < 3 || layout.count > 32) {
      bind(bitLoop);
      fastBit();
      return;
    }
    auto part = [&](Word index) { return model.data() + layout.offsets[index]; };
    for (Word a = 0; a < layout.count; ++a) {
      const auto h = hintFor(part(a));
      tables |= h == Hint::sse || h == Hint::mix;
      buckets |= h == Hint::history;
    }
    auto touch = [&] {
      for (i = 0; i < layout.count; ++i) {
        const auto* p = part(i);
        const auto h = hintFor(p);
        if (h == Hint::sse) {
          bits = p[1];
          touchSse(); // 32 words, possibly split across cache lines.
        } else if (h == Hint::mix) {
          bits = p[1];
          mask = p[5];
          mul = p[3];
          touchMix();
          if (mul >= 17)
            touchMixTail();
        }
      }
    };
    auto visit = [&] {
      for (i = 0; i < layout.count; ++i) {
        const auto* p = part(i);
        if (hintFor(p) == Hint::history) {
          rowbits = p[1] + 2;
          visitBucket();
        }
      }
    };
    const bool preview = !decode && layout.count >= 12 && (tables || buckets);
    if (preview)
      futureHints();
    // The encoder knows the complete byte and all eight prefixes.
    if (tables && !decode) {
      movz(WReg(17), Imm16(256));
      orr(WReg(17), WReg(17), WReg(27));
      for (int shift = 8; shift >= 1; --shift) {
        lsr(WReg(8), WReg(17), Imm5(shift));
        touch();
      }
    }
    if (buckets) {
      visitHead();
      visit();
      if (!decode) {
        visitBody();
        visit();
      }
    }
    if (preview)
      currentData();
    bind(bitLoop);
    fastBit();
    if (!decode)
      return;
    // Just before the fourth bit we have two candidates for the next
    // history row. MIX and SSE have two children until the eighth bit.
    if (buckets) {
      const auto skip = label();
      cmp(WReg(28), Imm12(8));
      b(Cond::lo, skip);
      cmp(WReg(28), Imm12(16));
      b(Cond::hs, skip);
      add(WReg(8), WReg(28), WReg(28));
      visit();
      add(WReg(8), WReg(8), Imm12(1));
      visit();
      bind(skip);
    }
    if (tables) {
      mov(WReg(8), WReg(28));
      touch();
      const auto skip = label();
      cmp(WReg(28), Imm12(128));
      b(Cond::hs, skip);
      add(WReg(8), WReg(28), WReg(28));
      touch();
      add(WReg(8), WReg(8), Imm12(1));
      touch();
      bind(skip);
    }
  }
  void mix(bool update) {
    // With a complete byte prefix, consecutive bits necessarily select
    // distinct rows. Fixed-row MIX has a load-after-store dependency and a
    // different break-even width. Keep very short and uncertain rows scalar.
    const bool prefix = bits >= 8 && mask == 255;
    const bool choose = options.mix == MixKernel::automatic;
    auto mode = options.mix;
    if (choose) {
      if (mul < 4 || (!prefix && mul < 16))
        mode = MixKernel::scalar;
      else
        mode = mul >= 24 ? MixKernel::dual : MixKernel::neon;
    }
    const bool vector = mul >= 4 && mode != MixKernel::scalar;
    const bool dual = mul >= 8 && mode == MixKernel::dual;
    const bool special = options.cssc && hasCssc();
    const bool overlap = vector && (options.vectorTail || (choose && prefix)) && mul % 4 >= 2;
    lane = 0;
    if (update) {
      mixUpdate();
      if (vector) {
        mixUpdInit();
        // Compute the overlapping tail from the pre-training weights. The
        // common lanes receive the exact same result, never a second update.
        if (overlap)
          tailLoad();
        for (; lane + 4 <= mul; lane += 4)
          mixUpdQuad();
        if (overlap) {
          tailStore();
          lane = mul;
        }
      }
      if (lane < mul)
        mixUpdTail();
      for (; lane < mul; ++lane)
        if (special)
          mixUpdCssc();
        else
          mixUpdScalar();
    } else {
      mixContext();
      mixPredict();
      if (vector) {
        mixVecStart();
        if (dual)
          mixAuxStart();
        for (; lane + 4 <= mul; lane += 4)
          if (dual && (lane & 4))
            mixAuxQuad();
          else
            mixPredQuad();
        if (dual)
          mixAuxCombine();
        mixVecReduce();
      } else
        mixPredInit();
      for (; lane < mul; ++lane)
        mixPredScalar();
      mixScale();
      if (special)
        mixClampCssc();
      else
        clamp2k();
    }
  }
  void train(Word limit) {
    trainStart();
    if (!options.immediate)
      trainLimit();
    trainCount();
    if (options.immediate)
      cmp(WReg(14), Imm12(limit));
    else
      cmp(WReg(14), WReg(12));
    trainResult();
  }
  void component(const Byte* p, bool update) {
    bits = p[1];
    switch (*p) {
    case CONS:
      break; // Predictor::init already wrote this p[i].
    case CM:
      if (update)
        train(4 * p[2]);
      else
        cmPredict();
      break;
    case ICM:
      if (update) {
        updateHist();
        icmUpdate();
      } else {
        hist();
        icmPredict();
      }
      break;
    case ISSE:
      j = p[2];
      if (update) {
        updateHist();
        isseUpdate();
      } else {
        hist();
        issePredict();
        clamp2k();
      }
      break;
    case MATCH:
      bufbits = p[2];
      if (update)
        matchUpdate();
      else
        matchPredict();
      break;
    case AVG:
      j = p[1];
      k = p[2];
      wt = p[3];
      if (!update)
        avgPredict();
      break;
    case MIX2:
      j = p[2];
      k = p[3];
      rate = p[4];
      mask = p[5];
      if (update)
        mix2Update();
      else {
        mixContext();
        mix2Predict();
      }
      break;
    case MIX:
      j = p[2];
      mul = p[3];
      rate = p[4];
      mask = p[5];
      mix(update);
      break;
    case SSE:
      j = p[2];
      ssebits = bits + 5;
      bits = ssebits;
      if (update)
        train(4 * p[4]);
      else
        ssePredict();
      break;
    default:
      throw Rejection::program;
    }
  }

  void predictBody(ModelBytes model, const ModelPlan& layout, Word early) {
    auto part = [&](Word index) { return model.data() + layout.offsets[index]; };
    if (layout.history) {
      // Only the first and fifth bits select new history rows.
      predictStart();
      auto afterRows = label();
      b(Cond::ne, afterRows);
      for (i = 0; i < layout.count; ++i) {
        auto p = part(i);
        if (*p == ICM || *p == ISSE) {
          rowbits = p[1] + 2;
          if (options.history & 1)
            findPacked();
          else
            findRow();
          if (cachedRow())
            saveHistoryRow();
        }
      }
      bind(afterRows);
    }
    if (early)
      knownTarget();
    for (i = 0; i < layout.count; ++i) {
      auto p = part(i);
#ifndef ZPAQ_A64_NO_TAIL_LINK
      if (*p == MIX2 && i > 0 && i + 3 == layout.count && *part(i - 1) == MIX &&
          p[2] == i - 1 && p[5] == 255 && hasCssc()) {
        const auto* a = part(i + 1);
        const auto* b = part(i + 2);
        if (*a == SSE && a[2] == i && *b == MIX2 && !b[1] && b[2] == i + 1 && b[3] == i) {
          bits = p[1];
          k = p[3];
          fromMix();
          ++i;
          ssebits = a[1] + 5;
          toSse();
          ++i;
          toFinal();
          continue;
        }
      }
#endif
      if (*p == ICM && (early & earlyIcm)) {
        hist();
        knownHistory();
        knownIcm();
      } else if (*p == ISSE && ((early & earlyIsse) || ((options.history & 2) && hasCssc()))) {
        j = p[2];
        const bool consecutive = i && *part(i - 1) == ISSE;
        // w10 holds p[i-1] after either history predictor. Keep it alive
        // through the table lookup instead of a store-to-load dependency.
        if ((options.history & 2) && i && j == i - 1 && (consecutive || *part(i - 1) == ICM))
          carry();
        else
          loadPrev();
        hist();
        if (early & earlyIsse) {
          knownHistory();
          if (hasCssc())
            knownIsseCssc();
          else
            knownIsse();
        } else {
          if (!consecutive)
            predBounds();
          isseChain();
        }
      } else
        component(p, false);
    }
    i = layout.count - 1;
  }
  void trainBody(ModelBytes model, const ModelPlan& layout, Word early) {
    updateStart();
    for (i = 0; i < layout.count; ++i) {
      auto p = model.data() + layout.offsets[i];
      if ((*p == ICM && (early & earlyIcm)) || (*p == ISSE && (early & earlyIsse)))
        continue;
      if (*p == ISSE && (options.history & 2) && hasCssc()) {
        j = p[2];
        updateHist();
        if (!i || model[layout.offsets[i - 1]] != ISSE)
          trainBounds();
        isseShort();
      } else
        component(p, true);
    }
  }
  void splitRange(bool decode) {
    if (decode) {
      const auto valid = label();
      fastDecRange();
      b(Cond::ls, valid);
      rangeError();
      bind(valid);
      if (options.branchDecode)
        decodeBranch();
      else
        decodeSelect();
      decodeRead();
    } else
      fastEncRange();
  }
  void byteBody(ModelBytes model, const ModelPlan& layout, bool decode) {
    const Word early = decode ? 0 : options.early;
#ifndef ZPAQ_A64_NO_ROW_CACHE
    rowStack = layout.history && layout.count > 2 && layout.count <= 32;
#endif
    if (rowStack)
      fastSaveRows();
    else
      fastSave();
    fastStart();
    if (options.pair && hasCssc() && pairShape(model)) {
      // The history rows are stable for a nibble. Predictions and
      // weights remain live in registers up to the training fragment.
      // External code sees only a finished byte, or the failing bit.
      pairStart();
#ifdef ZPAQ_A64_PAIR_LOOP
      constexpr bool expand = false;
#else
      constexpr bool expand = true;
#endif
      const auto outer = label(), inner = label(), bad = label();
      bind(outer);
      for (int bit = 0; bit < (expand ? 8 : 1); ++bit) {
        if (!(bit & 3)) {
          pairNibble();
          i = 0;
          rowbits = model[layout.offsets[0] + 1] + 2;
          findPacked();
          pairFirst();
          i = 1;
          rowbits = model[layout.offsets[1] + 1] + 2;
          findPacked();
          pairSecond();
        }
        if (!bit)
          bind(inner);
        pairPred();
        if (!expand) {
          pairRemember();
          splitRange(decode);
          pairTrain();
          pairRepeat();
          b(Cond::lo, inner);
          pairNext();
          b(Cond::lo, outer);
        } else {
          if (bit == 7)
            pairRemember();
          if (decode) {
            // All eight bits check both range bounds. Share the
            // corruption epilogue, which saves the current prediction.
            fastDecRange();
            b(Cond::hi, bad);
            if (options.branchDecode)
              decodeBranch();
            else
              decodeSelect();
            pairTrain();
            pairRead();
          } else {
            pairEncode();
            pairTrain();
            pairWrite();
          }
        }
      }
      if (options.program == PairProgram::order)
        implicitOrderOne();
      if (options.program == PairProgram::lz)
        implicitLzPair();
      fastEnd();
      bind(bad);
      if (expand && decode) {
        pairRemember();
        rangeError();
      }
      return;
    }
    auto again = label();
    hintRows(model, layout, decode, again);
    predictBody(model, layout, early);
    fastProb();
    splitRange(decode);
    fastTrain();
    trainBody(model, layout, early);
    fastLoop();
    b(Cond::lo, again);
    fastEnd();
    rowStack = false;
  }

public:
  explicit ModelCompiler(ModelOptions opts = {}) : options(opts) {}
  Words build(ModelBytes model, int& updateOffset) {
    const ModelPlan layout(model);
    check(bool(layout) && options.valid(), Rejection::program);
    if (options.program != PairProgram::none)
      check(pairShape(model) && hasCssc(), Rejection::program);
    const Word n = layout.count;
    reserve(n * 64 + 32, 10, 10);
    if (!options.fusion) {
      predictBody(model, layout, 0);
      predictEnd();
      updateOffset = int(size() * sizeof(Word));
      trainBody(model, layout, 0);
      updateEnd();
      return finish();
    }
    // The generic entries remain usable for short buffers and observable I/O.
    const auto predict = label(), encoder = label(), decoder = label();
    b(predict);
    if (options.fusion & encodeByte)
      b(encoder);
    else
      b(predict);
    if (options.fusion & decodeByte)
      b(decoder);
    else
      b(predict);
    bind(predict);
    predictBody(model, layout, 0);
    predictEnd();
    updateOffset = int(size() * sizeof(Word));
    trainBody(model, layout, 0);
    updateEnd();
    if (options.fusion & encodeByte) {
      bind(encoder);
      byteBody(model, layout, false);
    }
    if (options.fusion & decodeByte) {
      bind(decoder);
      byteBody(model, layout, true);
    }
    return finish();
  }
};

inline Target modelTarget(ModelOptions options) noexcept {
  Target t{EntryKind::predictor};
  t.options =
      Word(options.mix) | (Word(options.vectorTail) << 4) | (Word(options.immediate) << 5);
  t.options |= options.history << 6;
  t.options |= Word(options.program) << 10;
  // A paired model or early training can already set the CPU feature
  // bit. Distinguish the separate request to use CSSC for MIX clamps.
  t.options |= Word(options.cssc) << 9;
  if (options.fusion && options.pair && hasCssc()) {
    t.options |= 256;
    t.isa |= 2;
  }
  t.fusion = options.fusion | (options.early << 2) |
             (Word((options.fusion & decodeByte) && options.branchDecode) << 4);
  if (options.fusion == encodeByte)
    t.entry = EntryKind::encode;
  if (options.fusion == decodeByte)
    t.entry = EntryKind::decode;
  // Late fusion of MIX2 and SSE may also select FEAT_CSSC.
  if (hasCssc())
    t.isa |= 2;
  return t;
}
inline Image compileModel(ModelBytes model, ModelOptions options = {},
                          CacheReport* report = nullptr) noexcept {
  // Check before packing. Invalid option bits must not alias valid keys
  // and bypass the compiler's own check through an existing cache hit.
  if (!options.valid() ||
      (options.program != PairProgram::none && (!hasCssc() || !pairShape(model)))) {
    if (report)
      *report = {Decline::build};
    return {};
  }
  try {
    return bindCode(
        {modelTarget(options), {}, model},
        [&](int& offset) { return ModelCompiler(options).build(model, offset); }, report);
  } catch (Rejection) {
  } catch (const std::bad_alloc&) {
  } catch (const std::system_error&) {
  }
  return {};
}
} // namespace libzpaq::a64
