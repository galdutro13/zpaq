// The encoder is private to transforms.cpp. As with lz_steps, build a
// test-only translation unit with access checks disabled. No test hooks
// or access to private fields are needed in the production library.
#include "libzpaq/transforms.cpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>

using namespace libzpaq;
void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}

struct Tape {
  std::array<unsigned char, 8192> bytes;
  unsigned count = 0, base = 0;
  void put(unsigned value, unsigned width) {
    while (width--) {
      if (!(count % 8)) bytes.at(count / 8) = 0;
      bytes.at(count / 8) |= (value & 1) << (count % 8);
      ++count;
      value >>= 1;
    }
  }
  void gamma(unsigned length) {
    for (int b = int(std::bit_width(length)) - 2; b >= 0; --b) {
      put(1, 1);
      put(length >> b, 1);
    }
    put(0, 1);
  }
  void start(LZBuffer& z, unsigned prefix, unsigned alignment, unsigned where) {
    base = z.wpos = where;
    count = 0;
    z.nbits = alignment;
    z.bits = prefix & ((1u << alignment) - 1);
    put(prefix, alignment);
  }
  void check(LZBuffer& z) const {
    const auto bitCount = count % 8, whole = count / 8;
    if (z.nbits != bitCount || z.bits != (bitCount ? bytes[whole] : 0u) || z.wpos != base + whole ||
        std::memcmp(z.buf + base, bytes.data(), whole))
      throw std::runtime_error("pending bitstream differs");
    z.flush();
    const auto size = (count + 7) / 8;
    if (z.nbits || z.bits || z.wpos != base + size || std::memcmp(z.buf + base, bytes.data(), size))
      throw std::runtime_error("flushed bitstream differs");
  }
};

static unsigned matches(StringBuffer& data) {
  Tape tape;
  unsigned count = 0;
  for (int low = 0; low <= 7; ++low) {
    int args[9] = {4 + low, 1, 4, 0, 1, 12, 0};
    LZBuffer z(data, args);
    auto test = [&](unsigned n, unsigned bits, unsigned adjust, unsigned align) {
      const unsigned top = 1u << (bits + low);
      const unsigned offset = top + adjust - (1u << low) + 1;
      const unsigned pos = n < 256 && (count & 1) ? unsigned(LZBuffer::BUFSIZE) - 7 : count % 32;
      tape.start(z, count * 47, align, pos);
      tape.put(1 + bits / 8, 2);
      tape.put(bits % 8, 3);
      tape.gamma(n / 4);
      tape.put(n % 4, 2);
      tape.put(adjust, bits + low);
      z.write_match(n, offset);
      tape.check(z);
      ++count;
    };
    for (unsigned bits = 0; bits <= 23; ++bits) {
      const unsigned top = 1u << (bits + low);
      for (unsigned align = 0; align < 8; ++align) {
        for (unsigned adjust : {0u, top - 1, (top - 1) & 0xaaaaaaaaU}) {
          for (unsigned n = 4; n <= 258; ++n) test(n, bits, adjust, align);
          for (unsigned n : {511, 512, 1023, 16383, 16384, 32767, 32768, 49152})
            test(n, bits, adjust, align);
        }
      }
    }
  }
  return count;
}

static unsigned literals(StringBuffer& data) {
  unsigned count = 0;
  Tape tape;
  for (int level : {1, 2}) {
    int args[9] = {0, level, 4, 0, 1, 12, 0};
    LZBuffer z(data, args);
    for (unsigned align = 0; align < (level == 1 ? 8 : 1); ++align) {
      auto test = [&](unsigned n, unsigned begin) {
        tape.start(z, count * 13, align, begin);
        if (n && level == 1) {
          tape.put(0, 2);
          tape.gamma(n);
        }
        for (unsigned i = 0; i < n; ++i) {
          if (level == 2 && !(i % 64)) tape.put(std::min(64u, n - i) - 1, 8);
          tape.put(data.data()[begin + i], 8);
        }
        unsigned written = n;
        z.write_literal(begin + n, written);
        if (written) throw std::runtime_error("literal count");
        tape.check(z);
        ++count;
      };
      for (unsigned begin = 0; begin < 16; ++begin) {
        for (unsigned n = 0; n < 135; ++n) test(n, begin);
        for (unsigned n : {255, 256, 257, 4094, 4095, 4096, 4097}) test(n, begin);
      }
    }
  }
  return count;
}

int main() try {
  StringBuffer data;
  std::mt19937 rng(6715);
  for (unsigned i = 0; i < 8192; ++i) data.put(rng() & 255);
  auto a = matches(data), b = literals(data);
  std::printf("LZ bitstreams matches=%u literals=%u before/after flush OK\n", a, b);
  return 0;
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
