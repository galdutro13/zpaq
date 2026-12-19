// Compare both fused context programs with a single-opcode reference.
#include "observe.hpp"
#include "libzpaq/aarch64/pairs.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <array>
using namespace observer;
namespace jit = libzpaq::a64;
using Program = jit::PairProgram;
static Program programKind = Program::order;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
static unsigned calls = 0, reads = 0, steps = 0, guards = 0, special = 0;
static void create(ZPAQL& z, ZPAQL& post, int hh, int mb, bool mutant) {
  int args[9] = {};
  const auto config =
      makeConfig(programKind == Program::lz ? "x0,2,12,0,7,21,1c0,0,511i2" : "x0,3ci1", args);
  Compiler setup(config.c_str(), args, z, post, nullptr);
  require(jit::pairProgram(z) == programKind, "baseline program");
  z.header[2] = U8(hh);
  z.header[3] = U8(mb);
  if (mutant) {
    if (programKind == Program::order)
      z.header[z.hbegin + 8] = 51;
    else
      z.header[z.hbegin + 13] = 110;
  }
  require(jit::pairProgram(z) == (mutant ? Program::none : programKind), "guard");
}
static void single(int hh, int mb) {
  ZPAQL x, y, p, q;
  create(x, p, hh, mb, false);
  create(y, q, hh, mb, false);
  x.inith();
  y.inith();
  x.f = y.f = 1;
  x.c = y.c = 2;
  for (int j = 0; j < y.hend - y.hbegin; ++j) {
    y.header[y.hbegin + j] ^= 1;
    require(jit::pairProgram(y) == Program::none, "near program");
    y.header[y.hbegin + j] ^= 1;
    ++guards;
  }
  for (int n : {-1, 1}) {
    y.hend += n;
    require(jit::pairProgram(y) == Program::none, "length guard");
    y.hend -= n;
    ++guards;
  }
  for (int j = 0; j < 512; ++j) {
    const U32 symbol = j < 256 ? j : gen();
    runSteps(x, symbol);
    y.run0(symbol);
    sameVM(x, y);
    ++steps;
  }
}
static void stream(int hh, int mb, bool mutant) {
  location = "hh=" + std::to_string(hh) + " mb=" + std::to_string(mb) +
             " change=" + std::to_string(mutant);
  ZPAQL x, y, z, p, q, w;
  create(x, p, hh, mb, mutant);
  create(y, q, hh, mb, mutant);
  create(z, w, hh, mb, mutant);
  Encoder ref(x), current(y);
  StringBuffer gold(8192), result(8192);
  gold.put(0);
  result.put(0);
  gold.resize(0);
  result.resize(0);
  ref.out = &gold;
  current.out = &result;
  ref.init();
  current.init();
  z.inith();
  x.rcode_size = ref.pr.pcode_size = -1;
  current.pr.pcode_size = 0;
  require(current.pr.bindByte(1), "encode");
  auto image = current.pr.pcode;
  bool allowed = hh >= 9 && !mutant && jit::hasCssc() && jit::ModelOptions{}.pair;
#if defined(ZPAQ_A64_NO_PAIR_HASH)
  allowed = false;
#endif
#if defined(ZPAQ_A64_NO_ORDER)
  if (programKind == Program::order)
    allowed = false;
#endif
#if defined(ZPAQ_A64_NO_LZ_HASH)
  if (programKind == Program::lz)
    allowed = false;
#endif
  const int required = allowed ? jit::pairBits(programKind) : 0;
  compare(required, current.pr.pcode_size & jit::pairMask, "encode binding");
  if (required)
    ++special;
  x.c = y.c = z.c = 9;
  x.f = y.f = z.f = 1;
  auto edge = [&](unsigned i) {
    if (i % 23u && i > 96u)
      return;
    static constexpr U32 values[] = {0,  1,  2,   3,   4,           20,         63,
                                     64, 65, 255, 256, 0xffffffffu, 0x80000001u};
    x.r[1] = y.r[1] = z.r[1] = values[i % std::size(values)];
    x.r[2] = y.r[2] = z.r[2] = values[(i / 3) % std::size(values)];
  };
  Bytes bytes(1024);
  auto check = [&](auto& a, auto& b) {
    sameVM(x, y);
    sameVM(x, z);
    sameModel(a.pr, b.pr, 2);
  };
  for (unsigned i = 0; i < bytes.size(); ++i) {
    edge(i);
    const U8 c = bytes[i] = i < 256 ? U8(i) : i < 512 ? 0 : U8(gen());
    runSteps(z, c);
    ref.compress(c);
    current.compress(c);
    sameEncoder(ref, current, gold, result);
    check(ref, current);
    ++calls;
    if ((i & 31) == 31 && !mutant) {
      // Dropping to the scalar entries for one byte must retain the hash state.
      require(image == current.pr.pcode, "unstable binding");
      current.pr.pcode_size ^= jit::encodeByte;
      current.pr.pcode_size |= jit::noExtension;
    } else if ((i & 31) == 0 && i && !mutant) {
      current.pr.pcode_size = (current.pr.pcode_size & ~jit::noExtension) | jit::encodeByte;
    }
  }
  ref.compress(-1);
  current.compress(-1);
  for (int i = 0; i < 36; ++i) {
    gold.put(0);
    result.put(0);
  }
  Decoder a(x), b(y);
  a.in = &gold;
  b.in = &result;
  a.init();
  b.init();
  z.inith();
  x.rcode_size = a.pr.pcode_size = -1;
  b.pr.pcode_size = 0;
  require(b.pr.bindByte(2), "decode");
  compare(required, b.pr.pcode_size & jit::pairMask, "decode binding");
  if (required)
    ++special;
  x.c = y.c = z.c = 9;
  x.f = y.f = z.f = 1;
  unsigned k = 0;
  for (U8 c : bytes) {
    edge(k++);
    runSteps(z, c);
    compare(int(c), a.decompress(), "gold");
    compare(int(c), b.decompress(), "round trip");
    sameDecoder(a, b);
    check(a, b);
    ++reads;
  }
  compare(-1, a.decompress(), "end");
  compare(-1, b.decompress(), "end");
  sameDecoder(a, b);
}
static void keys() {
  jit::ModelOptions options;
  options.fusion = 3;
  options.pair = true;
  const Bytes model{2, ICM, 5, ISSE, 11, 0, 0};
  require(jit::pairShape(model), "paired shape");
  auto other = model;
  other[1] = CONS;
  require(jit::ModelPlan(other) && !jit::pairShape(other), "foreign model");
  options.program = Program::order;
  for (int k = 0; k < 4; ++k) {
    auto bad = options;
    if (k == 0)
      bad.fusion = 0;
    if (k == 1)
      bad.pair = false;
    if (k == 2)
      bad.program = Program(3);
    if (k == 3)
      bad.program = Program(1u << 22);
    jit::CacheReport report;
    require(!bad.valid() && !jit::compileModel(model, bad, &report) &&
                report.reason == jit::Decline::build,
            "invalid context tag");
  }
  require(!jit::compileModel(other, options), "wrong paired model");
  if (!jit::hasCssc()) {
    require(!jit::compileModel(model, options), "unsupported CPU");
    return;
  }
  std::array<jit::Image, 3> images;
  for (Program k : {Program::none, Program::lz, Program::order}) {
    options.program = k;
    auto& image = images[unsigned(k)];
    image = jit::compileModel(model, options);
    require(image && !(image.update & ~jit::updateMask), "context image");
#ifndef ZPAQ_A64_UNCACHED
    auto next = jit::compileModel(model, options);
    require(next.hit && next.start == image.start, "cache hit");
#endif
    for (unsigned j = 0; j < unsigned(k); ++j) {
      require(image.start != images[j].start, "context collision");
      require(image.bytes != images[j].bytes ||
                  std::memcmp(image.start, images[j].start, image.bytes),
              "same image for different programs");
    }
  }
}

int main() try {
  keys();
  for (auto kind : {Program::order, Program::lz}) {
    programKind = kind;
    for (int hh : {0, 1, 8, 9, 10})
      for (int mb : {0, 5, 16}) {
        single(hh, mb);
        stream(hh, mb, false);
        stream(hh, mb, true);
      }
  }
  std::printf(
      "Context pair %u steps, %u guards, %u encodes, %u decodes, %u flagged bindings OK\n",
      steps, guards, calls, reads, special);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
