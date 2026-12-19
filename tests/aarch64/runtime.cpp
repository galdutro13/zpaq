// Publication, interrupted writes and host-side fallback before VM integration.
#include "abi.hpp"
#include "observe.hpp"
#include <limits>
#include <sys/resource.h>
#include <time.h>

using namespace observer;
namespace jit = libzpaq::a64;
using Word = jit::Word;
using Function = Word (*)(Word);
using jit::Imm12;
using jit::WReg;

void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}

static jit::Words function(int length = 2) {
  jit::Assembler a;
  a.reserve(length);
  for (int i = 2; i < length; ++i) a.mov(WReg(9), WReg(0));
  a.add(WReg(0), WReg(0), Imm12(17));
  a.ret();
  return a.finish();
}

static void checkDispatch(const jit::Image& image) {
  ZPAQL oracle, selected;
  program(oracle, {135, 17, 57, 56, 0}, true);
  program(selected, {135, 17, 57, 56, 0}, true);
  for (Word i = 0; i < 1024; ++i) {
    Word input = i * 0x10001001u;
    oracle.run0(input);
    if (image) {
      selected.a = jit::invoke<Function>(image.start, input);
      selected.outc(selected.a & 255);
      selected.pc = selected.hbegin + 4;
    } else
      selected.run0(input);
    sameVM(oracle, selected);
    compare(selected.bufptr, int(i + 1), "duplicate output");
  }
}

static void test(bool expectDenied) {
  auto code = function();
  for (auto policy : {jit::Availability::denied, jit::Availability::reservationFailed}) {
    jit::Arena a(256, policy);
    auto failed = a.publish(code);
    require(!failed && !a.used() && !a.reserved(), "unavailable JIT published code");
    checkDispatch(failed);
  }
  require(!jit::Arena(0).reserved(), "empty arena");
  require(!jit::Arena(jit::Arena::maxBytes + 1).reserved(), "oversize arena");
  jit::Arena a(256);
  if (expectDenied) {
    require(!a.reserved(), "policy should have denied reservation");
    checkDispatch(a.publish(code));
    std::puts("denied at process level, interpreter output OK");
    return;
  }
  require(a.reserved() == 256 && !a.used(), "JIT unavailable");
  require(!a.publish({}) && !a.publish(code, -1) && !a.publish(code, 2) && !a.publish(code, 8),
          "invalid entry offset");
  require(!a.publish(function(65)) && !a.used(), "capacity rejection");
  auto first = a.publish(code);
  require(first && first.bytes == 8 && a.used() == 64 && std::uintptr_t(first.start) % 64 == 0,
          "first entry alignment");
  require(!std::memcmp(first.start, code.data(), 8), "published bytes");
  checkDispatch(first);
  for (int i = 0; i < 64; ++i) {
    const auto partial = a.publish(function(16), 0, nullptr, jit::CopyMode::interrupt);
    require(!partial && a.used() == 64, "incomplete publication");
    require(jit::invoke<Function>(first.start, 25u) == 42, "RX restoration after interruption");
    if (!i) checkDispatch(partial);
  }
  jit::Assembler sp;
  sp.stackPointer(jit::XReg(0));
  sp.ret();
  auto stack = a.publish(sp.finish());
  require(bool(stack), "stack probe");
  std::uintptr_t address = 0;
  AbiArgs args{25};
  require(!zpaq_test_abi(stack.start, args.data(), &address) && address && !(address & 15),
          "SP alignment and preserved registers");
  require(!zpaq_test_abi(first.start, args.data(), &address) && address == 42, "scalar ABI");
  // Negative control uses the trampoline, which saves and restores the caller's x19.
  jit::Assembler negative;
  negative.movz(WReg(19), jit::Imm16(5));
  negative.ret();
  const auto clobber = a.publish(negative.finish());
  require(clobber && zpaq_test_abi(clobber.start, args.data(), &address) == 2, "ABI observer");
  auto last = a.publish(function(16), 4);
  require(last && last.update == 4 && a.used() == a.reserved(), "exact fill");
  const auto full = a.publish(code);
  require(!full && a.used() == a.reserved(), "arena overflow");
  checkDispatch(full);
  checkDispatch(first);
  checkDispatch(last);
  require(!std::memcmp(first.start, code.data(), 8), "first image overwritten");
  std::puts(
      "ARM64 ABI x19-x29, d8-d15, 16-byte SP, negative control, 64 interrupted writes,"
      " denial, reservation failure, saturation and interpreter output OK");
}

static std::uint64_t now() {
  return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

__attribute__((noinline)) static Word native(Word value) {
  asm volatile("" : "+r"(value));
  return value + 17;
}

template <class Call>
double calls(Call fn) {
  constexpr unsigned iterations = 1024;
  Word x = 10;
  auto start = now();
  for (unsigned i = 0; i < iterations; ++i) x = fn(x);
  double ns = double(now() - start) / iterations;
  require(x == 10 + iterations * 17, "call result");
  return ns;
}

static void measure(int cold = 0) {
  std::puts(
      "length,trial,policy_and_reserve_ns,emit_ns,copy_ns,protect_ns,sync_ns,publish_ns,"
      "first_ns,jit_ns,native_ns,denied_ns,interpreted_ns,used,reserved,rss");
  jit::Arena unavailable(128, jit::Availability::denied);
  ZPAQL reference;
  program(reference, {135, 17, 56, 0});
  for (int size : {2, 4096}) {
    if (cold && size != cold) continue;
    for (int iteration = 0; iteration <= (cold ? 0 : 200); ++iteration) {
      const auto t = now();
      jit::Arena a;
      auto start = now();
      const auto code = function(size);
      const auto assembled = now();
      jit::PublishTimes times;
      auto image = a.publish(code, 0, &times);
      const auto written = now();
      require(bool(image), "benchmark refused");
      auto v = jit::invoke<Function>(image.start, 25u);
      const auto called = now();
      require(v == 42, "bench result");
      double hot = calls([&](Word x) { return jit::invoke<Function>(image.start, x); });
      double direct = calls(native);
      double denied = calls([&](Word x) {
        require(!unavailable.publish(code), "unexpected publish");
        reference.run0(x);
        return reference.a;
      });
      double interp = calls([&](Word x) {
        reference.run0(x);
        return reference.a;
      });
      rusage usage{};
      getrusage(RUSAGE_SELF, &usage);
      std::printf("%d,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.4f,%.4f,%.4f,%.4f,%zu,%zu,%ld\n",
                  size, iteration, start - t, assembled - start, times.copy, times.protect,
                  times.synchronize, written - assembled, called - written, hot, direct, denied,
                  interp, a.used(), a.reserved(), usage.ru_maxrss);
    }
  }
}
int main(int argc, char** argv) try {
  if (argc == 2 && std::strcmp(argv[1], "--measure") == 0)
    measure();
  else if (argc == 2 && std::strcmp(argv[1], "--cold-short") == 0)
    measure(2);
  else if (argc == 2 && std::strcmp(argv[1], "--cold-long") == 0)
    measure(4096);
  else
    test(argc == 2 && std::strcmp(argv[1], "--denied") == 0);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "ERROR %s\n", e.what());
  return 1;
}
