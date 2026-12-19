// Leaf kernel timing with either one row or the eight-bit MIX context. The host bit/byte loop,
// HCOMP and executable publication are deliberately outside the measurement.
#include "mix.hpp"
#include <array>
#include <chrono>
#include <algorithm>
#include <numeric>
using namespace mix_test;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static long long tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
static bool varied = false, pinned = false;
struct End {
  std::vector<U32> weights;
  unsigned sum = 0;
  int pred = 0;
  bool operator==(const End&) const = default;
};
struct Measurement {
  double pred, train, joint;
  End endTrain, endJoint;
};
static Measurement run(Predictor& p, int width, const std::array<U32, 254>& weights,
                       const Bytes& bits) {
  U32* row = &p.comp[width].cm[0];
  const size_t n = p.comp[width].cm.size();
  auto reset = [&] {
    for (size_t k = 0; k < n; k += width) std::copy_n(weights.data(), width, row + k);
  };
  auto save = [&](End& e, unsigned sum) {
    e.sum = sum;
    e.pred = p.p[width];
    e.weights.assign(row, row + n);
  };
  auto predict = [&](int prefix = 1) {
    return jit::invoke<jit::Prediction>(p.pcode, p.comp, p.p, p.h, prefix, 1, p.squasht + 2048,
                                        p.stretcht, p.dt2k);
  };
  auto train = [&](int bit) {
    jit::invoke<jit::Training>(p.pcode + p.pcode_size, p.comp, p.p, p.h, bit, 1, p.squasht + 2048,
                               p.st.ns, p.dt);
  };
  reset();
  unsigned sum = 0;
  auto start = tick();
  for (size_t i = 0; i < bits.size(); ++i) sum += predict();
  auto split = tick();
  for (int bit : bits) train(bit);
  auto stop = tick();
  Measurement m{};
  save(m.endTrain, sum);
  m.pred = double(split - start) / bits.size();
  m.train = double(stop - split) / bits.size();
  reset();
  sum = 0;
  Bytes prefixes(bits.size(), 1);
  if (varied)
    for (size_t i = 1; i < bits.size(); ++i)
      prefixes[i] = prefixes[i - 1] >= 128 ? 1 : prefixes[i - 1] * 2 + bits[i - 1];
  start = tick();
  for (size_t i = 0; i < bits.size(); ++i) {
    sum += predict(prefixes[i]);
    train(bits[i]);
  }
  stop = tick();
  save(m.endJoint, sum);
  m.joint = double(stop - start) / bits.size();
  return m;
}
static void benchmark(int width) {
  auto cfg = model(width);
  if (varied || pinned) {
    cfg.replace(cfg.find(" mix 0 0 "), 9, " mix 8 0 ");
    cfg.replace(cfg.find(" 255 255 hcomp"), 8, " 24 255");
  }
  location = "MIX width=" + std::to_string(width);
  ZPAQL z, q;
  Compiler c(cfg.c_str(), nullptr, z, q, nullptr);
  Predictor p(z);
  p.init();
  Images images(z);
  Bytes bits(8192);
  std::array<U32, 254> weights{};
  std::array<size_t, count> order{};
  std::iota(order.begin(), order.end(), 0);
  for (int series = 0; series < 3; ++series)
    for (int pair = 0; pair <= 21; ++pair) {
      for (int i = 0; i < width; ++i) {
        p.p[i] = int(gen() % 4096) - 2048;
        weights[i] = U32(int(gen() % 1048576) - 524288);
      }
      for (auto& bit : bits) bit = gen() & 1;
      std::shuffle(order.begin(), order.end(), gen);
      Measurement expected{};
      for (size_t slot = 0; slot < count; ++slot) {
        const size_t i = order[slot], which = series == 0 ? 0 : i;
        images.select(p, which);
        const auto m = run(p, width, weights, bits);
        if (!slot)
          expected = m;
        else
          require(m.endTrain == expected.endTrain && m.endJoint == expected.endJoint,
                  "different leaf results");
        std::printf("%d,%d,%d,%zu,%s,%s,%d,%zu,%d,%d,%.6f,%.6f,%.6f\n", width, series, pair, slot,
                    variants[i].name, variants[which].name, int(jit::hasCssc()), bits.size(),
                    images.entry[which].bytes, images.entry[which].update, m.pred, m.train,
                    m.joint);
      }
    }
  std::fflush(stdout);
}
int main(int argc, char** argv) {
  std::puts(
      "width,series,pair,slot,target,actual,cssc,bits,code_bytes,entry,pred_ns,train_ns,joint_ns");
  if (argc > 1 && (std::string(argv[1]) == "--varied" || std::string(argv[1]) == "--pinned")) {
    varied = std::string(argv[1]) == "--varied";
    pinned = !varied;
    --argc;
    ++argv;
  }
  if (argc > 1) {
    for (int i = 1; i < argc; ++i) {
      const int width = std::stoi(argv[i]);
      require(width > 0 && width <= 254, "width");
      benchmark(width);
    }
  } else
    for (int width : {1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,  17,
                      18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 31, 32, 48, 64, 127, 254})
      benchmark(width);
}
