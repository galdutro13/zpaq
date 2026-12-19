// History-table collisions, partial corruption and full-byte model state.
// Test generated entries directly, independent of codec admission thresholds.
#include "observe.hpp"
#include "abi.hpp"
#include "libzpaq/aarch64/comp.hpp"
#include <algorithm>
#include <array>
#include <type_traits>
using namespace observer;
namespace jit = libzpaq::a64;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
static unsigned checks, errors, updates;
static std::string spec(int n, int exponent, bool cascade) {
  std::string config = "comp 6 4 0 0 " + std::to_string(n);
  if (n == 2)
    return config + " 0 icm " + std::to_string(exponent) + " 1 isse 1 0 hcomp halt end";
  const int histories = n - (cascade ? 5 : 2);
  for (int j = 0; j < histories; ++j) {
    config += " " + std::to_string(j);
    auto bits = std::to_string(j ? j % 5 : exponent);
    if (j % 7 == 0)
      config += " icm " + bits;
    else
      config += " isse " + bits + " " + std::to_string(j - 1);
  }
  if (cascade) {
    const auto str = [](int j) { return std::to_string(j); };
    return config + " " + str(n - 5) + " mix 8 0 " + str(n - 5) + " 24 255 " + str(n - 4) +
           " mix 9 0 " + str(n - 4) + " 12 255 " + str(n - 3) + " mix2 8 " + str(n - 4) + " " +
           str(n - 5) + " 24 255 " + str(n - 2) + " sse 10 " + str(n - 3) + " 32 255 " +
           str(n - 1) + " mix2 0 " + str(n - 2) + " " + str(n - 3) + " 24 255 hcomp halt end";
  }
  return config + " " + std::to_string(n - 2) + " mix 9 0 " + std::to_string(n - 2) +
         " 24 255 " + std::to_string(n - 1) + " sse 10 " + std::to_string(n - 2) +
         " 8 255 hcomp halt end";
}
static void prepare(Predictor& p, int n, int exponent, U32 k, bool cascade) {
  p.c8 = p.hmap4 = 1;
  for (int j = 0; j < n; ++j) {
    p.h[j] = U32(k * 179 + 31 * j);
    if (n > 2 && j >= n - (cascade ? 5 : 2))
      continue;
    const unsigned bits = 2 + (j ? j % 5 : exponent);
    // Place the first candidate in each of the four possible lanes of
    // the last group. Tags and priorities include all tie combinations.
    U32 lane = U32(k + j) & 3;
    U32 first = (1u << bits) - 4 + lane;
    U32 tag = U8(93 * k + j);
    p.h[j] = (first | (tag << bits)) - 16;
    auto& ht = p.comp[j].ht;
    const unsigned hits = k % 8;
    U32 state = k / 8;
    for (unsigned row = 0; row < 3; ++row) {
      const U32 index = (first ^ row) * 16;
      ht[index] = U8(tag + !(hits & (1u << row)));
      ht[index + 1] = std::array<U8, 3>{0, 1, 255}[state % 3];
      state /= 3;
      for (unsigned z = 2; z < 16; ++z)
        ht[index + z] = U8(k + 37 * j + 13 * z + 17 * row);
    }
  }
}
template <bool decode> static void test(int n, int exponent, int runs, bool cascade = false) {
  auto model = spec(n, exponent, cascade);
  ZPAQL x, y, a, b;
  Compiler left(model.c_str(), nullptr, x, a, nullptr),
      right(model.c_str(), nullptr, y, b, nullptr);
  std::conditional_t<decode, Decoder, Encoder> ref(x);
  Predictor target(y);
  ref.init();
  target.init();
  x.rcode_size = y.rcode_size = -1;
  StringBuffer output;
  if constexpr (!decode)
    ref.out = &output;
  auto code = jit::ModelBytes(&y.header[6], size_t(y.cend - 6));
  std::array<jit::Image, 4> images;
  for (unsigned i = 0; i < 4; ++i) {
    jit::ModelOptions options;
    options.fusion = 3;
    options.early = i;
    images[i] = jit::compileModel(code, options);
    require(bool(images[i]), "byte compilation");
  }
  for (int i = 0; i < runs; ++i) {
    location = std::string(decode ? "read" : "write") + " n=" + std::to_string(n) +
               " exponent=" + std::to_string(exponent) + " k=" + std::to_string(i);
    prepare(ref.pr, n, exponent, i, cascade);
    prepare(target, n, exponent, i, cascade);
    std::array<U8, 34> io{};
    for (auto& c : io)
      c = U8(gen());
    auto before = io;
    U32 payload = U8(gen());
    ref.low = 1;
    ref.high = ~0u;
    unsigned wanted = 0;
    if constexpr (decode) {
      payload = i % 19 == 0 ? 0 : gen() | 1u;
      if (n == 2 && i < 32) {
        // At each split follow bit 0 toward the inclusive upper endpoint.
        // Force low to wrap after 1..7 good bits. An all-zero refill then
        // falls outside the range, after exactly that many updates.
        wanted = i % 7 + 1;
        for (auto* pr : {&ref.pr, &target}) {
          auto& weights = pr->comp[1].cm;
          std::fill_n(&weights[0], weights.size(), 0);
        }
        io.fill(0);
        before = io;
        ref.high = payload = 0x01000000;
        ref.low = ref.high - ((U32(1) << wanted) - 1);
      }
      if (i % 113 == 47) {
        ref.low = 1;
        ref.high = 0x7fffffff;
        payload = 0x80000000;
      }
      ref.curr = payload;
      ref.rpos = 0;
      ref.wpos = 32;
      std::memcpy(&ref.buf[0], io.data() + 1, 32);
    } else
      output.resize(0);
    jit::RangeFrame frame{target.st.ns, target.dt, ref.low, ref.high, payload, nullptr};
    int byte = 0;
    try {
      for (int s = 7; s >= 0; --s) {
        const int p = ref.pr.predict0() * 2 + 1;
        int bit;
        if constexpr (decode)
          bit = ref.decode(p);
        else {
          bit = (payload >> s) & 1;
          ref.encode(bit, p);
        }
        byte = byte * 2 + bit;
        ref.pr.update0(bit);
        ++updates;
      }
    } catch (const std::runtime_error& ex) {
      require(decode && std::string(ex.what()) == "archive corrupted", "decoder exception");
      byte = -1;
      ++errors;
    }
    const auto offset = decode ? jit::decodeOffset : jit::encodeOffset;
    auto image = images[(i / 7) % 4];
    // Supply unrelated, maximally distant hashes for the next symbol.
    // They must never participate in the current prediction or training.
    std::array<U32, 32> future{};
    const bool hint = !decode && n >= 12 && n <= 32 && (i & 1);
    if (hint) {
      for (int j = 0; j < n; ++j)
        future[j] = ~target.h[j];
      frame.hash.h = future.data();
      frame.hash.c = U8(payload ^ 255);
    }
    const auto original = future;
    AbiArgs args{uintptr_t(target.comp),     uintptr_t(target.p),
                 uintptr_t(target.h),        uintptr_t(&frame),
                 uintptr_t(&io[1]),          uintptr_t(target.squasht + 2048),
                 uintptr_t(target.stretcht), uintptr_t(target.dt2k)};
    uintptr_t got = 0;
    require(!zpaq_test_abi(image.start + offset, args.data(), &got), "ABI");
    require(future == original, "future context clobbered");
    compare(byte, int(U32(got)), "byte");
    compare(ref.low, frame.low, "low");
    compare(ref.high, frame.high, "high");
    if constexpr (decode) {
      compare(ref.curr, frame.current, "curr");
      require(io == before && frame.next == &io[1] + ref.rpos, "decoder pointer");
    } else {
      require(output.size() <= 32 && frame.next == &io[1] + output.size(), "encoder pointer");
      if (output.size())
        std::memcpy(&before[1], output.c_str(), output.size());
      require(io == before, "extra encoder write");
    }
    if (byte < 0) {
      target.c8 = frame.prefix;
      if (n == 2) {
        if (wanted)
          compare(int(1u << wanted), int(frame.prefix), "error position");
        int prefix = frame.prefix;
        int h = 1;
        int bits = 0;
        for (int t = prefix; t > 1; t >>= 1)
          ++bits;
        for (int t = 1; t <= bits; ++t) {
          const int bit = prefix >> (bits - t) & 1;
          h = t == 4 ? ((h & 15) * 2 + bit) * 16 + 1 : (h & 0x1f0) | ((h * 2 + bit) & 15);
        }
        target.hmap4 = h;
      } else
        target.hmap4 = frame.history;
    } else
      target.finishByte(byte);
    if (wanted)
      require(byte < 0, "corruption control");
    sameModel(ref.pr, target, n);
    sameVM(x, y);
    ++checks;
  }
}
int main() try {
  for (int n : {2, 4, 13, 25, 26, 27, 28, 29, 30, 33}) {
    test<false>(n, 0, 216);
    test<true>(n, 0, 216);
  }
  for (int width : {11, 15, 16}) {
    test<false>(2, width, 64);
    test<true>(2, width, 64);
    test<false>(30, width, 48);
    test<true>(30, width, 48);
  }
  for (int n : {9, 10, 13, 19, 21, 23, 25, 27, 28, 29, 30, 31, 33, 37}) {
    test<false>(n, 0, 216, true);
    test<true>(n, 0, 216, true);
  }
  for (int width : {11, 15, 16}) {
    test<false>(30, width, 48, true);
    test<true>(30, width, 48, true);
  }
  require(errors && updates && checks, "history coverage");
  std::printf("%u calls, %u updates, %u corrupted prefixes, ABI, model and range OK\n", checks,
              updates, errors);
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
