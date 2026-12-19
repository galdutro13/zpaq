// Paired VM measurements, with identical COMP and PCOMP inputs on both sides.
// Compile times exclude publication. The full archive campaign includes it.
#include "observe.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <chrono>
#include <fstream>
#include <array>

using namespace observer;
namespace jit = libzpaq::a64;
namespace opt = jit::ssa;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static long long tick() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
struct Image {
  int mask, budget;
  jit::Image text;
  opt::Stats stats;
  jit::Words generate(const Bytes& bytes, unsigned mb, unsigned hb) {
    const jit::FlowGraph graph(bytes);
    if (mask < 0) return jit::VmCompiler(mb, hb).compile(graph);
    const opt::Plan plan(graph, {U32(mask), unsigned(budget)});
    return jit::VmCompiler(mb, hb).compile(plan, &stats);
  }
};
struct Output : Writer {
  std::string data;
  void put(int) override { fail("put"); }
  void write(const char* p, int n) override { data.append(p, n); }
};
static void test(int id, const std::string& method, bool post, const Bytes& source,
                 const Bytes& data) {
  location = method;
  ZPAQL ctx[2], aux[2];
  Predictor pred[2] = {{ctx[0]}, {ctx[1]}};
  int args[9]{};
  auto config = makeConfig(method.c_str(), args);
  Compiler ca(config.c_str(), args, ctx[0], aux[0], nullptr),
      cb(config.c_str(), args, ctx[1], aux[1], nullptr);
  ZPAQL& z = post ? aux[0] : ctx[0];
  Bytes code(&z.header[z.hbegin], &z.header[z.hend]);
  int mb = z.header[post ? 5 : 3], hb = z.header[post ? 4 : 2];
  jit::Image comp;
  if (!post) {
    comp = jit::compileModel({&z.header[6], size_t(z.cend - 6)});
    require(bool(comp), "COMP");
    for (auto& pr : pred) {
      pr.init();
      pr.pcode = comp.start;
      pr.pcode_size = comp.update;
    }
  }
  Bytes bits(8192);
  for (auto& x : bits) x = gen() & 1;
  ZPAQL vm[2];
  Output out[2];
  std::vector<Image> variants;
  for (int mask :
       {-1, 0, 1, 2, 4, 8, 16, 32, 64, 126, 125, 123, 119, 111, 95, 63, 127, 48, 80, 112, 20})
    variants.push_back({mask, 5, {}, {}});
  variants.push_back({127, 2, {}, {}});
  for (auto& x : variants) {
    x.text = jit::arena().publish(x.generate(code, mb, hb));
    require(bool(x.text), "SSA publication");
  }
  std::vector<std::pair<size_t, size_t>> pairs;
  for (size_t i = 1; i < variants.size(); ++i) pairs.emplace_back(i >= 2 && i <= 8 ? 1 : 0, i);
  for (size_t i = 9; i <= 15; ++i) pairs.emplace_back(i, 16);
  const int batch = std::clamp(1024 / int(code.size()), 2, 16);
  for (int series = 1; series <= 2; ++series)
    for (int round = 0; round <= 21; ++round) {
      std::rotate(pairs.begin(), pairs.begin() + 5, pairs.end());
      for (auto [l, r] : pairs) {
        U32 checks[2]{};
        for (int slot = 0; slot < 2; ++slot) {
          int role = (round + series + slot) & 1;
          auto& x = variants[role ? r : l];
          const auto start = tick();
          for (int i = 0; i < batch; ++i) {
            auto words = x.generate(code, mb, hb);
            require(words.size() * 4 == size_t(x.text.bytes), "nondeterministic size");
            asm volatile("" ::"r"(&words) : "memory");
          }
          const double compile = double(tick() - start) / batch;
          auto& machine = vm[role];
          program(machine, code, post, U8(hb), U8(mb));
          machine.rcode = x.text.start;
          machine.rcode_size = x.text.bytes;
          if (post) {
            auto& output = out[role];
            output.data.clear();
            output.data.reserve(source.size());
            machine.output = &output;
            if (machine.outbuf.isize() != 8192) machine.outbuf.resize(8192);
          }
          const auto begin = tick();
          for (auto y : data) machine.run(y);
          if (post) {
            machine.run(~0u);
            machine.flush();
          }
          const auto time = tick() - begin;
          double cost = 0;
          if (post) {
            require(out[role].data.size() == source.size(), "PCOMP size");
            compareData(source.data(), reinterpret_cast<const U8*>(out[role].data.data()),
                        source.size(), "PCOMP bytes");
          } else {
            ctx[role].rcode = x.text.start;
            ctx[role].rcode_size = x.text.bytes;
            auto& model = pred[role];
            const auto t = tick();
            for (auto y : bits) {
              checks[role] += model.predict();
              model.update(y);
            }
            cost = double(tick() - t) / bits.size();
          }
          const auto& s = x.stats;
          std::printf(
              "%c%d,%d,%d,%zu,%zu,%d,%d,%d,%d,%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%.2f,%.5f,%.5f\n",
              post ? 'P' : 'H', id, series, round, l, r, slot, role, x.mask, x.budget,
              x.text.bytes / 4, s.folded, s.unmasked, s.dead, s.copies, s.fused, s.loads, s.grouped,
              s.stackLoads, s.stackStores, compile, double(time) / data.size(), cost);
        }
        compare(checks[0], checks[1], "COMP trajectory");
        sameVM(vm[0], vm[1]);
      }
    }
  if (!post) sameModel(pred[0], pred[1], ctx[0].header[6]);
  std::fflush(stdout);
}
int main() {
  std::ifstream methods("tests/aarch64/models.txt");
  require(bool(methods), "methods");
  std::string method;
  Bytes data(16384);
  for (size_t i = 0; i < data.size(); ++i) data[i] = i % 41 < 20 ? U8(gen()) : U8(i % 41 + '0');
  int h = 0, p = 0;
  std::puts(
      "id,series,round,left,right,slot,role,mask,registers,words,folded,masks,dead,copies,fused,"
      "direct,runs,stack_loads,stack_stores,compile_ns,ns_byte,ns_bit");
  while (std::getline(methods, method)) {
    int args[9]{};
    auto config = makeConfig(method.c_str(), args);
    ZPAQL a, b;
    Compiler c(config.c_str(), args, a, b, nullptr);
    if (a.header[6]) test(++h, method, false, data, data);
    if (!args[1]) continue;
    StringBuffer input, archive;
    input.write(reinterpret_cast<const char*>(data.data()), int(data.size()));
    compressBlock(&input, &archive, method.c_str());
    Decompresser d;
    d.setInput(&archive);
    require(d.findBlock() && d.findFilename(), "segment");
    d.readComment();
    require(d.decompress(0) && d.pp.state == 5, "PCOMP");
    Bytes symbols;
    for (int y; (y = d.dec.decompress()) != -1;) symbols.push_back(U8(y));
    test(++p, method, true, data, symbols);
  }
  require(h == 9 && p == 7, "inventory");
}
