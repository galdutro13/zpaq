// Compile-time measurements only. No page publication in the timed loops.
#include "observe.hpp"
#include "libzpaq/aarch64/vm.hpp"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
using namespace observer;
namespace jit = libzpaq::a64;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static std::string hex(jit::Program code) {
  std::ostringstream text;
  text << std::hex << std::setfill('0');
  for (auto byte : code) text << std::setw(2) << unsigned(byte);
  return text.str();
}
template <class Fn>
static double measure(int count, Fn f) {
  auto start = Clock::now();
  for (int i = 0; i < count; ++i) {
    auto x = f();
    // Prevent dead-code elimination, including destruction costs.
    asm volatile("" ::"r"(&x) : "memory");
  }
  return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / count;
}
static void test(const std::string& key, jit::Program code, int mb, int hb) {
  location = key;
  const jit::FlowGraph graph(code);
  std::vector<bool> covered(code.size());
  for (auto pc : graph.order)
    for (int i = 0; i < graph.nodes[pc].width; ++i) covered.at(pc + i) = true;
  auto direct = [&] { return jit::VmCompiler(mb, hb).direct(code); };
  auto inspect = [&] { return jit::FlowGraph(code); };
  auto emit = [&] { return jit::VmCompiler(mb, hb).compile(graph); };
  auto compile = [&] { return jit::VmCompiler(mb, hb).compile(code); };
  size_t linear = 0;
  try {
    linear = 4 * direct().size();
  } catch (jit::Rejection) {
    require(code.size() > 4096, "unexpected direct failure");
  }
  const size_t native = 4 * compile().size();
  require(native == 4 * emit().size(), "emission discrepancy");
  const auto coverage = std::count(covered.begin(), covered.end(), true);
  const int batch = std::clamp(4096 / int(code.size()), 1, 128);
  for (int series = 0; series < 3; ++series)
    for (int pair = 0; pair <= 21; ++pair) {
      const double analysis = measure(batch, inspect), emission = measure(batch, emit);
      double a = 0, b = 0;
      for (int slot = 0; slot < 2; ++slot) {
        if (pair % 2 == slot)
          b = series || !linear ? measure(batch, compile) : measure(batch, direct);
        else
          a = linear ? measure(batch, direct) : 0;
      }
      std::printf("%s,%d,%d,%zu,%zu,%zu,%zu,%zu,%u,%u,%zu,%zu,%d,%.3f,%.3f,%.3f,%.3f\n",
                  key.c_str(), series, pair, code.size(), graph.order.size(), size_t(coverage),
                  code.size() - coverage, graph.blocks.size(), graph.edges, graph.outputs, linear,
                  native, batch, analysis, emission, a, b);
    }
}
int main(int argc, char** argv) {
  require(argc == 2, "flow_bench inventory.tsv");
  std::ifstream input("tests/aarch64/models.txt");
  std::ofstream inv(argv[1]);
  require(input && inv, "inventory");
  std::puts(
      "id,series,pair,source,reachable_pcs,covered_bytes,unused_bytes,blocks,edges,outs,direct_"
      "bytes,ir_bytes,batch,analysis_ns,emission_ns,left_ns,right_ns");
  std::string method;
  int h = 0, p = 0;
  while (std::getline(input, method)) {
    ZPAQL a, b;
    int args[9]{};
    auto spec = makeConfig(method.c_str(), args);
    Compiler compiler(spec.c_str(), args, a, b, nullptr);
    for (auto* z : {&a, &b}) {
      bool post = z == &b;
      if (z->hend <= z->hbegin + 1 || (!post && !z->header[6])) continue;
      jit::Program code(&z->header[z->hbegin], z->hend - z->hbegin);
      std::string id = post ? "P" : "H";
      inv << method << "\t" << id << "\t" << hex(code) << "\n";
      test(id + std::to_string(post ? ++p : ++h), code, z->header[post ? 5 : 3],
           z->header[post ? 4 : 2]);
    }
    if (a.header[6]) inv << method << "\tC\t" << hex({&a.header[6], size_t(a.cend - 6)}) << "\n";
  }
  require(h == 9 && p == 7, "unexpected VM counts");
  for (int n : {64, 256, 4096, 4097}) {
    Bytes code(n, 1);
    code[n - 2] = 56;
    code.back() = 0;
    test("dense" + std::to_string(n), code, 5, 4);
    code[0] = 56;
    test("sparse" + std::to_string(n), code, 5, 4);
  }
}
