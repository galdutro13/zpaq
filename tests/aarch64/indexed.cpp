// Indexed CLI extraction against the ordinary sliced Decompresser. Keep
// validation of the output byte count separate from the fragment payload.
#include "observe.hpp"
#include "third_party/divsufsort/divsufsort.h"
#include "libzpaq/aarch64/indexed.hpp"
#include <algorithm>
#include <array>
#include <numeric>
using namespace observer;

void libzpaq::error(const char* s) { throw std::runtime_error(s); }

namespace {
size_t cases, lz, rewinds, trees;

struct Source final : Reader {
  const Bytes& bytes;
  size_t chunk, pos = 0, rewinds = 0;
  size_t tell() const { return pos; }
  void seek(size_t where, int whence) {
    require(whence == SEEK_SET && where < pos, "unexpected seek");
    pos = where;
    ++rewinds;
  }
  explicit Source(const Bytes& data, size_t block) : bytes(data), chunk(block) {}
  int read(char* buf, int n) override {
    const auto take = std::min({bytes.size() - pos, size_t(n), chunk});
    if (take) std::memcpy(buf, bytes.data() + pos, take);
    pos += take;
    return int(take);
  }
  int get() override { return pos < bytes.size() ? bytes[pos++] : -1; }
};

Bytes encode(const Bytes& data, const char* method) {
  StringBuffer in, out;
  in.write(reinterpret_cast<const char*>(data.data()), int(data.size()));
  compressBlock(&in, &out, method, "payload", "jDC\1");
  return {out.data(), out.data() + out.size()};
}

struct Result {
  Bytes bytes;
  bool direct, rewound;
};
Result extract(const Bytes& wire, size_t size, size_t minimum, size_t chunk,
               bool fast, int adjust = 0) {
  Source source(wire, chunk);
  StringBuffer out;
  out.setLimit(size);
  Decompresser d;
  d.setInput(&source);
  d.setOutput(&out);
  require(d.findBlock() && d.findFilename(), "missing header");
  d.readComment();
  if (fast) {
    const size_t extent = wire.size() - source.pos + d.buffered() + adjust;
    IndexedBlock::extract(d, source, extent, size, minimum, out);
  } else {
    while (out.size() < minimum && d.decompress(1 << 14)) {}
  }
  require(out.size() >= minimum, "short output");
  return {{out.data(), out.data() + out.size()}, d.decode_state == Decompresser::FIRSTSEG,
          source.rewinds == 1};
}

void slices(const Bytes& data, const char* method, bool lazy) {
  const Bytes wire = encode(data, method);
  const auto n = data.size();
  for (size_t tail : {0u, 12u, 504u, 16405u}) {
    if (n <= tail) continue;
    const auto plain = extract(wire, n, n - tail, 65536, false);
    require(plain.bytes.size() <= n, "too many bytes");
    compareData(plain.bytes.data(), data.data(), plain.bytes.size(), "reference");
    for (size_t chunk : {65536u, 4093u, 311u}) {
      const auto result = extract(wire, n, n - tail, chunk, true);
      require(plain.bytes == result.bytes, "slice size or payload");
      if (result.direct) {
        require(lazy, "unexpected direct LZ");
        ++lz;
      }
      rewinds += result.rewound;
      ++cases;
    }
  }
  if (!lazy) return;
  for (int adjust : {-1, 1, 4}) {
    auto result = extract(wire, n, n, 65536, true, adjust);
    require(!result.direct && result.bytes == data, "wrong block extent");
    ++cases;
  }
  // A broken trailer or a bad advertised size must not commit scratch
  // data. The normal CLI stops once the required fragments are visible.
  auto changed = wire;
  changed.back() ^= 1;
  const auto bad = extract(changed, n, n, 65536, true);
  require(!bad.direct && bad.bytes == data, "bad trailer");
  const auto larger = extract(wire, n + 1, n, 65536, true);
  require(!larger.direct && larger.bytes == data, "bad size");
  cases += 2;
}

// Build small BWT columns without divsufsort, including repeated
// suffixes, the largest byte and a primary row at either extreme.
void columns() {
  for (size_t n = 1; n <= 128; ++n) {
    Bytes data(n), column(n + 5), dest(n);
    std::vector<U32> order(n), links(n + 1);
    for (unsigned alphabet : {1, 2, 3, 17, 256}) {
      for (auto& c : data) c = 255 - gen() % alphabet;
      std::iota(order.begin(), order.end(), 0);
      std::sort(order.begin(), order.end(), [&](auto a, auto b) {
        return std::lexicographical_compare(data.begin() + a, data.end(),
                                            data.begin() + b, data.end());
      });
      column[0] = data.back();
      for (size_t i = 0; i < n; ++i) {
        column[i + 1] = order[i] ? data[order[i] - 1] : 255;
        if (!order[i]) column[n + 1] = i + 1;
      }
      require(indexed::inverse(column, links, dest) && data == dest, "inverse BWT");
      column[n + 1] = 0;
      require(!indexed::inverse(column, links, dest), "zero primary");
      column[n + 1] = n + 1;
      require(!indexed::inverse(column, links, dest), "primary past end");
      ++trees;
    }
  }
  Bytes dest(3);
  std::array<U32, 4> links{};
  require(!indexed::inverse(Bytes{0, 255, 1, 2, 1, 0, 0, 0}, links, dest), "short cycle");
  require(!indexed::inverse(Bytes{0, 255, 1, 2, 2, 0, 0, 0}, links, dest), "missing marker");
}

// Construct bitstreams independently of the encoder. Cover every offset
// width available in a 16 MiB history and the maximum encoder match.
struct Codes {
  Bytes body, decoded;
  size_t bits = 0;
  void put(unsigned x, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
      if (bits % 8 == 0) body.push_back(0);
      body.back() |= ((x >> i) & 1) << (bits++ % 8);
    }
  }
  void gamma(unsigned n) {
    for (int k = int(std::bit_width(n)) - 2; k >= 0; --k) {
      put(1, 1);
      put(n >> k, 1);
    }
    put(0, 1);
  }
  void literal(unsigned n) {
    put(0, 2);
    gamma(n);
    for (unsigned i = 0; i < n; ++i) {
      decoded.push_back(gen());
      put(decoded.back(), 8);
    }
  }
  void match(unsigned distance, unsigned n) {
    const auto k = std::bit_width(distance) - 1;
    put(1 + k / 8, 2);
    put(k, 3);
    gamma(n / 4);
    put(n, 2);
    put(distance, k);
    for (unsigned j = 0; j < n; ++j) {
      const auto c = decoded[decoded.size() - distance];
      decoded.push_back(c);
    }
  }
  void check() {
    body.resize(body.size() + 8);
    Bytes actual(decoded.size());
    require(indexed::expand(body, actual, decoded.size()) == actual.size(), "token count");
    require(actual == decoded, "token contents");
    if (bits % 8) {
      body[bits / 8] |= 128;
      require(!indexed::expand(body, actual, decoded.size()), "nonzero trailing bits");
    }
    body.resize(body.size() - 1);
    require(!indexed::expand(body, actual, decoded.size()), "missing final byte");
  }
};

void tokens() {
  for (unsigned phase = 0; phase < 8; ++phase) {
    Codes stream;
    stream.literal(9);
    for (unsigned i = 0; i < phase; ++i) stream.match(2, 4);
    for (unsigned n = 1; n <= 64; ++n) {
      stream.literal(n);
      stream.match(n, n + 3);
    }
    for (unsigned n : {127, 128, 255, 256, 511, 512, 1023, 1024, 4095, 4096}) {
      stream.literal(n);
      stream.match(1, n);
    }
    for (unsigned k = 0; k < (phase ? 20 : 24); ++k) {
      while (stream.decoded.size() <= (1u << k) + 1024) stream.match(13, 49152);
      stream.match((1u << k) + (gen() % std::min(1024u, 1u << k)), 65);
    }
    stream.check();
  }
}

// Put the last required OUT on either side of a decoder request.
// Give the ordinary decoder exactly the same valid, independently
// constructed payload and retain the encoder's header and checksum.
void boundaries() {
  size_t early = 0, complete = 0;
  for (unsigned saved = 5; saved <= 36; ++saved) {
    Codes code;
    for (unsigned i = 0; i < 3; ++i) code.literal(4096);
    code.literal(4096 - saved);
    code.match(7, saved);
    code.literal(32);
    auto wire = encode(code.decoded, "x0,1,5,0,3,20");
    const auto& program = a64::lazy2;
    const auto start = std::search(wire.begin(), wire.end(), std::begin(program), std::end(program));
    require(start != wire.end() && start - wire.begin() >= 7, "missing PCOMP");
    const size_t frame = size_t(start - wire.begin()) - 7;
    require(frame + 4 + a64::StoredBlock::length(&wire[frame]) + 26 == wire.size(),
            "single frame required");
    wire.erase(start + sizeof(program), wire.end() - 26);
    wire.insert(wire.end() - 26, code.body.begin(), code.body.end());
    const size_t size = 3 + sizeof(program) + code.body.size();
    for (unsigned j = 0; j < 4; ++j) wire[frame + j] = size >> (24 - 8 * j);
    const auto actual = extract(wire, code.decoded.size(), indexed::slice, 65536, true);
    const auto ref = extract(wire, code.decoded.size(), indexed::slice, 65536, false);
    require(actual.bytes == ref.bytes && std::equal(ref.bytes.begin(), ref.bytes.end(),
                                                   code.decoded.begin()), "request boundary");
#ifndef ZPAQ_A64_NO_INDEXED_LZ
    require(actual.direct, "direct request boundary");
#endif
    early += ref.bytes.size() == indexed::slice;
    complete += ref.bytes.size() == code.decoded.size();
    ++cases;
    lz += actual.direct;
  }
  require(early && complete && early + complete == 32, "missing request outcome");
}

void largeColumns() {
  for (unsigned n : {131071, 262144, 475765, 524287, 524288, 524289, 1048664}) {
    Bytes src(n), column(n + 5), output(n);
    std::vector<int> scratch(n + 1);
    std::vector<U32> links(n + 1);
    for (unsigned alphabet : {1, 4, 256}) {
      for (auto& c : src) c = 255 - gen() % alphabet;
      const int primary = divbwt(src.data(), column.data(), scratch.data(), int(n));
      require(primary > 0 && primary <= int(n), "forward BWT");
      std::memmove(column.data() + primary + 1, column.data() + primary, n - primary);
      column[primary] = 255;
      std::memcpy(&column[n + 1], &primary, 4);
      require(indexed::inverse(column, links, output) && output == src, "large BWT column");
      ++trees;
    }
  }
}

void literalAndMatch() {
  for (size_t distance = 1; distance <= 66; ++distance)
    for (size_t n = 1; n <= 512; ++n) {
      Bytes data(distance + n + 1, 0xcc);
      for (size_t i = 0; i < distance; ++i) data[i] = gen();
      indexed::repeat(data.data() + distance, distance, n);
      for (size_t i = 0; i < n; ++i)
        require(data[distance + i] == data[i % distance], "overlap");
      require(data.back() == 0xcc, "copy guard");
    }
  // Invalid bitstreams may use the VM's zero-filled history. They must
  // never read outside the smaller window of the direct decoder.
  Bytes dest(64);
  for (size_t i = 0; i < 65536; ++i) {
    Bytes bits(10);
    bits[0] = i;
    bits[1] = i >> 8;
    require(!indexed::expand(bits, dest, 64), "impossible prefix");
  }
}
}  // namespace

int main() try {
  literalAndMatch();
  tokens();
  boundaries();
  largeColumns();
  columns();
  for (size_t n : {4096, 16383, 16384, 16385, 32792, 65535, 65536, 65574, 131101, 263169}) {
    Bytes data(n);
    for (size_t i = 0; i < n; ++i) data[i] = i % 9 < 5 ? 'a' + i % 5 : gen();
    slices(data, "x0,1,5,0,3,20", true);
    if (n == 65574 || n == 263169) {
      slices(data, "x0,3ci1", false);
      slices(data, "x0,5,5,0,3,20", false);
      slices(data, "0", false);
    }
  }
#ifndef ZPAQ_A64_NO_INDEXED_LZ
  require(lz && rewinds, "direct extraction or short read fallback missing");
#endif
  std::printf("indexed: %zu comparisons, %zu direct LZ, %zu rewinds, %zu BWT columns OK\n",
              cases, lz, rewinds, trees);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
