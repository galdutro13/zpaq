// ZPAQ 7.15. Public domain. See COPYING.
#include "libzpaq/aarch64/streaming.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
using namespace libzpaq::a64;
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
struct Span {
  size_t page = size_t(sysconf(_SC_PAGESIZE));
  size_t size = page * 4;
  Byte* buf = static_cast<Byte*>(
      mmap(nullptr, size + 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0));
  Span() {
    if (buf == MAP_FAILED)
      throw std::runtime_error("guard allocation");
    if (mprotect(buf + page, size, PROT_READ | PROT_WRITE)) {
      munmap(buf, size + page * 2);
      throw std::runtime_error("guard page");
    }
  }
  ~Span() {
    munmap(buf, size + page * 2);
  }
  Span(const Span&) = delete;
  Byte* end() {
    return buf + page + size;
  }
};
static void encode(Bytes& framed, Bytes& raw, size_t n, size_t mtu, std::mt19937& gen) {
  raw.resize(n);
  for (auto& byte : raw)
    byte = Byte(gen());
  framed.clear();
  size_t left = n + 1, i = 0;
  while (left) {
    size_t now = std::min(left, mtu);
    for (int bit : {24, 16, 8, 0})
      framed.push_back(Byte(now >> bit));
    for (size_t j = 0; j < now; ++j) {
      framed.push_back(i ? raw[i - 1] : Byte(0));
      ++i;
    }
    left -= now;
  }
  framed.insert(framed.end(), 4, 0);
}
static size_t boundaries() {
  Span src, dst;
  Bytes framed, raw;
  size_t trials = 0;
  std::mt19937 gen(715);
  for (size_t n = 0; n <= 2113; ++n) {
    for (size_t mtu : {1, 17, 8192}) {
      encode(framed, raw, n, mtu, gen);
      if (framed.size() > src.size || n + 16 > dst.size)
        throw std::runtime_error("insufficient pages");
      Byte* p = src.end() - framed.size();
      Byte* q = dst.end() - n;
      std::memcpy(p, framed.data(), framed.size());
      for (auto useSme : {false, true}) {
        std::memset(q - 16, 0xa5, n + 16);
        if (useSme) {
#ifdef ZPAQ_A64_STREAMING_COPY
          if (!streamingAvailable())
            continue;
          copyStreaming(p, q);
#else
          continue;
#endif
        } else {
          StoredBlock block{p, n};
          if (transfer(block, q))
            throw std::runtime_error("short copy selection");
        }
        if ((n && std::memcmp(q, raw.data(), n)) ||
            !std::all_of(q - 16, q, [](Byte b) { return b == 0xa5; }) ||
            std::memcmp(p, framed.data(), framed.size()))
          throw std::runtime_error("guarded copy");
        ++trials;
      }
    }
  }
  return trials;
}

static void concurrent() {
  // Exercise the first use concurrently. The library and test may not
  // assume SME2, even on a host that understands the intrinsics.
  std::atomic<bool> failed{false};
  std::array<std::thread, 8> workers;
  for (size_t i = 0; i < workers.size(); ++i)
    workers[i] = std::thread([&, i] {
      std::mt19937 gen(unsigned(747 + i));
      for (size_t n : {streamingThreshold, streamingThreshold - 1, streamingThreshold + 1,
                       size_t(475717), size_t(524288), size_t(1048577)}) {
        Bytes framed, raw, output(n + 16, 0x5a);
        encode(framed, raw, n, 65536 - i, gen);
        const Bytes original(framed);
        const bool used = transfer({framed.data(), n}, output.data() + i);
        if (used != (n >= streamingThreshold && streamingAvailable()) || framed != original ||
            !std::equal(raw.begin(), raw.end(), output.data() + i) ||
            !std::all_of(output.data(), output.data() + i, [](Byte b) { return b == 0x5a; }) ||
            !std::all_of(output.data() + i + n, output.data() + output.size(),
                         [](Byte b) { return b == 0x5a; }))
          failed = true;
      }
    });
  for (auto& th : workers)
    th.join();
  if (failed)
    throw std::runtime_error("concurrent block transfer");
}
} // namespace
int main() try {
  concurrent();
  const size_t trials = boundaries();
  std::printf("SME2 selected=%d guarded tails=%zu concurrent=48 OK\n",
              int(streamingAvailable()), trials);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
