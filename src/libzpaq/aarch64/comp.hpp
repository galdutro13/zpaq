// Emit position-independent predictor and training entry points from validated COMP.
// The header is immutable during compilation. All live pointers are call arguments.
#pragma once
#include "model.hpp"
#include "runtime.hpp"
#include "fragments.hpp"
#include <system_error>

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

struct ModelOptions {
#ifdef ZPAQ_A64_TRAIN_IMM
  bool immediate = true;
#else
  bool immediate = false;
#endif
};

class ModelCompiler final : private Fragments {
  ModelOptions options;
  void mix(bool update) {
    if (update) {
      mixUpdate();
      mixUpdTail();
    } else {
      mixContext();
      mixPredict();
      mixPredInit();
    }
    for (lane = 0; lane < mul; ++lane)
      if (update)
        mixUpdScalar();
      else
        mixPredScalar();
    if (!update) {
      mixScale();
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

inline Image compileModel(ModelBytes model, ModelOptions options = {}) noexcept {
  try {
    int offset = 0;
    auto words = ModelCompiler(options).build(model, offset);
    return arena().publish(words, offset);
  } catch (Rejection) {
  } catch (const std::bad_alloc&) {
  } catch (const std::system_error&) {
  }
  return {};
}
}  // namespace libzpaq::a64
