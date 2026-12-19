// Repeated, independent streams for measuring the cost per bit. HCOMP is
// interpreted on every route. Only the joint loop is free of per-bit clocks.
#include "observe.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <chrono>
#include <fstream>
#include <memory>
#include <array>

using namespace observer;
namespace jit = libzpaq::a64;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static long long tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
struct Stream {
  ZPAQL z;
  Predictor pr{z};
  explicit Stream(const std::string& method) {
    ZPAQL post;
    int args[9]{};
    auto cfg = makeConfig(method.c_str(), args);
    Compiler compiler(cfg.c_str(), args, z, post, nullptr);
    pr.init();
    z.rcode_size = -1;
  }
};
struct Timing {
  long long joint = 0, pred = 0, train = 0;
  U32 check = 0;
};
template <bool native>
static Timing timeBits(Predictor& p, const Bytes& data, const Bytes& samples) {
  Timing t;
  auto predict = [&]() { return native ? p.predict() : p.predict0(); };
  auto train = [&](int y) {
    if (native)
      p.update(y);
    else
      p.update0(y);
  };
  const auto start = tick();
  for (int y : data) {
    t.check += predict();
    train(y);
  }
  t.joint = tick() - start;
  for (int y : samples) {
    const auto first = tick();
    const int value = predict();
    const auto middle = tick();
    train(y);
    const auto last = tick();
    t.check += value;
    t.pred += middle - first;
    t.train += last - middle;
  }
  return t;
}
static void bench(int id, const std::string& method) {
  location = method;
  std::array<std::unique_ptr<Stream>, 3> v;
  for (auto& s : v) s = std::make_unique<Stream>(method);
  auto& z = v[0]->z;
  const jit::ModelBytes code(&z.header[6], z.cend - 6);
  jit::ModelPlan plan(code);
  require(bool(plan), "unexpected preflight refusal");
  int trained = 0;
  for (jit::Word i = 0; i < plan.count; ++i) {
    auto type = code[plan.offsets[i]];
    trained += type == CM || type == SSE;
  }
  std::array<jit::Image, 3> images{};
  for (int role = 1; role < 3; ++role) {
    jit::ModelOptions options;
    options.immediate = role == 2;
    auto image = images[role] = jit::compileModel(code, options);
    require(bool(image), "model refused");
    v[role]->pr.pcode = image.start;
    v[role]->pr.pcode_size = image.update;
  }
  compare(images[1].bytes - images[2].bytes, trained * 4, "limit loads");
  Bytes data(8192), samples(8192);
  for (int series = 0; series < 3; ++series)
    for (int pair = 0; pair <= 21; ++pair) {
      for (auto& x : data) x = gen() & 1;
      // Separate trace so the split loop does not replay the just-trained stream.
      for (auto& x : samples) x = gen() & 1;
      long long cost = 0;
      for (size_t j = 0; j < data.size(); ++j) {
        const auto a = tick();
        const auto b = tick();
        const auto c = tick();
        cost += c - a;
        require(b >= a && c >= b, "nonmonotonic clock");
      }
      std::array<Timing, 3> times{};
      for (int slot = 0; slot < 3; ++slot) {
        const int role = (slot + pair + series) % 3;
        const auto image = images[role];
        auto& pr = v[role]->pr;
        double build = 0;
        if (role) {
          jit::ModelOptions opt;
          opt.immediate = role == 2;
          const auto start = tick();
          for (int rep = 0; rep < 16; ++rep) {
            int offset = 0;
            const auto words = jit::ModelCompiler(opt).build(code, offset);
            require(words.size() * 4 == size_t(image.bytes) && offset == image.update,
                    "image size");
          }
          build = double(tick() - start) / 16;
        }
        bool native = series != 0 && role != 0;
        auto t = times[role] =
            native ? timeBits<true>(pr, data, samples) : timeBits<false>(pr, data, samples);
        const double n = data.size();
        std::printf("%d,%u,%llu,%d,%d,%d,%d,%d,%d,%zu,%d,%d,%.2f,%.4f,%.4f,%.4f,%.4f\n", id,
                    plan.count, (unsigned long long)plan.tableBytes, trained, series, pair, slot,
                    role, int(native), data.size(), image.bytes, image.update, build,
                    cost / (2 * n), t.pred / n, t.train / n, t.joint / n);
      }
      require(times[0].check == times[1].check && times[1].check == times[2].check,
              "probabilities");
      if (pair == 21) {
        for (int role = 1; role < 3; ++role) {
          sameModel(v[0]->pr, v[role]->pr, plan.count);
          sameVM(v[0]->z, v[role]->z);
        }
      }
    }
  std::fflush(stdout);
}
int main() {
  std::ifstream file("tests/aarch64/models.txt");
  require(bool(file), "no model inventory");
  std::string method;
  int id = 0;
  std::puts(
      "model,components,table_bytes,limits,series,pair,slot,role,native,bits,code_bytes,update_"
      "offset,build_ns,tick_ns,pred_gross_ns,train_gross_ns,joint_ns");
  while (std::getline(file, method)) {
    ZPAQL h, p;
    int args[9]{};
    auto cfg = makeConfig(method.c_str(), args);
    Compiler compiler(cfg.c_str(), args, h, p, nullptr);
    if (h.header[6]) bench(++id, method);
  }
  require(id == 9, "model count");
}
