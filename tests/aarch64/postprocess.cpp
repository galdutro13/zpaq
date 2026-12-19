// Steady-state PCOMP latency after the first symbol, without the arithmetic decoder.
// The full operation is measured separately in campaign.py.
#include "observe.hpp"
#include <chrono>
#include <fstream>
using namespace observer;
using Clock = std::chrono::steady_clock;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static auto ticks() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch())
      .count();
}
struct Output : Writer {
  std::string bytes;
  int calls = 0;
  void put(int) override { fail("unexpected put"); }
  void write(const char* p, int n) override {
    bytes.append(p, n);
    ++calls;
  }
};
int main() {
  std::ifstream inventory("tests/aarch64/models.txt");
  require(bool(inventory), "no inventory");
  std::string data(32768, 0);
  for (size_t i = 0; i < data.size(); ++i) data[i] = i % 41 < 20 ? char(gen()) : char(i % 41 + '0');
  std::string method;
  int id = 0;
  std::puts(
      "model,series,pair,role,slot,route,input,output,calls,entries,flushes,code_bytes,first_ns,"
      "loop_ns");
  while (std::getline(inventory, method)) {
    int args[9]{};
    makeConfig(method.c_str(), args);
    if (!args[1]) continue;
    location = method;
    ++id;
    StringBuffer input, archive;
    input.write(data.data(), int(data.size()));
    compressBlock(&input, &archive, method.c_str());
    Decompresser d;
    d.setInput(&archive);
    require(d.findBlock() && d.findFilename(), "missing segment");
    d.readComment();
    require(d.decompress(0) && d.pp.state == 5, "PCOMP not ready");
    Bytes symbols;
    for (int c; (c = d.dec.decompress()) != -1;) symbols.push_back(U8(c));
    auto& p = d.pp.z;
    Bytes code(&p.header[p.hbegin], &p.header[p.hend]);
    require(symbols.size() > 100, "too few symbols");
    Output outputs[2];
    ZPAQL vms[2];
    for (int series = 0; series < 3; ++series)
      for (int pair = 0; pair <= 21; ++pair) {
        for (int slot = 0; slot < 2; ++slot) {
          bool right = pair % 2 == slot, compiled = right && series != 0;
          auto& z = vms[right];
          auto& output = outputs[right];
          program(z, code, true, p.header[4], p.header[5]);
          z.outbuf.resize(8192);
          output.bytes.clear();
          output.bytes.reserve(data.size());
          output.calls = 0;
          z.output = &output;
          auto start = ticks();
          if (compiled)
            z.run(symbols[0]);
          else
            z.run0(symbols[0]);
          auto ready = ticks();
          if (compiled) {
            for (size_t i = 1; i < symbols.size(); ++i) z.run(symbols[i]);
            z.run(~0u);
          } else {
            for (size_t i = 1; i < symbols.size(); ++i) z.run0(symbols[i]);
            z.run0(~0u);
          }
          z.flush();
          auto stop = ticks();
          require(output.bytes == data && bool(z.rcode) == compiled, "PCOMP output/route");
          int flushes = output.calls - 1;
          std::printf("%d,%d,%d,%c,%d,%s,%zu,%zu,%zu,%zu,%d,%d,%lld,%lld\n", id, series, pair,
                      right ? 'B' : 'A', slot, compiled ? "jit" : "interpreter", symbols.size(),
                      data.size(), symbols.size() + 1, compiled ? symbols.size() + 1 + flushes : 0,
                      flushes, z.rcode_size, ready - start, stop - ready);
        }
        sameVM(vms[0], vms[1]);
      }
    std::fflush(stdout);
  }
  require(id == 7, "PCOMP models");
}
