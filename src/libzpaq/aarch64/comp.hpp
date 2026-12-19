// Emit position-independent predictor and training entry points from validated COMP.
// The header is immutable during compilation. All live pointers are call arguments.
#pragma once
#include "model.hpp"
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
              std::is_standard_layout_v<Array<Word>> && std::is_standard_layout_v<Array<Byte>> &&
              std::is_standard_layout_v<Array<U16>> && sizeof(int) == 4 && sizeof(short) == 2);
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
enum class MixKernel { scalar, neon, dual, automatic };
struct ModelOptions {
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
        if (overlap) tailLoad();
        for (; lane + 4 <= mul; lane += 4) mixUpdQuad();
        if (overlap) {
          tailStore();
          lane = mul;
        }
      }
      if (lane < mul) mixUpdTail();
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
        if (dual) mixAuxStart();
        for (; lane + 4 <= mul; lane += 4)
          if (dual && (lane & 4))
            mixAuxQuad();
          else
            mixPredQuad();
        if (dual) mixAuxCombine();
        mixVecReduce();
      } else
        mixPredInit();
      for (; lane < mul; ++lane) mixPredScalar();
      mixScale();
      if (special)
        mixClampCssc();
      else
        clamp2k();
    }
  }
  void train(Word limit) {
    trainStart();
    if (!options.immediate) trainLimit();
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
        break;  // Predictor::init already wrote this p[i].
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
        if (!update) avgPredict();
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

 public:
  explicit ModelCompiler(ModelOptions opts = {}) : options(opts) {}
  Words build(ModelBytes model, int& updateOffset) {
    const ModelPlan layout(model);
    check(bool(layout), Rejection::program);
    const Word n = layout.count;
    reserve(n * 64 + 32, 1, 1);
    auto part = [&](Word index) { return model.data() + layout.offsets[index]; };
    if (layout.history) {
      // Only the first and fifth bit require new ICM/ISSE rows. Data tables
      // belong to individual components, so all row selections can go first.
      predictStart();
      auto afterRows = label();
      b(Cond::ne, afterRows);
      for (i = 0; i < n; ++i) {
        auto p = part(i);
        if (*p == ICM || *p == ISSE) {
          rowbits = p[1] + 2;
          findRow();
        }
      }
      bind(afterRows);
    }
    for (i = 0; i < n; ++i) component(part(i), false);
    i = n - 1;
    predictEnd();
    updateOffset = int(size() * sizeof(Word));
    updateStart();
    for (i = 0; i < n; ++i) component(part(i), true);
    updateEnd();
    return finish();
  }
};

inline Target modelTarget(ModelOptions options) noexcept {
  Target t{EntryKind::predictor};
  t.options = Word(options.mix) | (Word(options.vectorTail) << 4) | (Word(options.immediate) << 5);
  if (options.cssc && hasCssc()) t.isa |= 2;
  return t;
}
inline Image compileModel(ModelBytes model, ModelOptions options = {},
                          CacheReport* report = nullptr) noexcept {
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
}  // namespace libzpaq::a64
