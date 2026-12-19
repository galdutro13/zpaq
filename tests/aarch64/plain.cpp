// Compare complete in-memory transfers with the public streaming decoder.
// A derived StringBuffer forces the generic path for the same encoded bytes.
#include "observe.hpp"
#include "libzpaq/aarch64/stored.hpp"
#include <iterator>
#include <algorithm>
using namespace observer;
using Block = libzpaq::a64::StoredBlock;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
struct Other : StringBuffer {
  using StringBuffer::StringBuffer;
};
static unsigned cases, accepted, failures, refused;
static Bytes arch(unsigned n, bool checksum = true, const char* method = "0") {
  std::string raw(n, ' ');
  for (char& x : raw)
    x = char(gen());
  StringBuffer src, dst;
  src.write(raw.data(), n);
  compressBlock(&src, &dst, method, "f", "example", checksum);
  return {dst.data(), dst.data() + dst.size()};
}
static void compareTransfer(const Bytes& data, size_t initial = 0, size_t prefix = 0,
                            size_t limit = size_t(-1)) {
  ++cases;
  location = "size=" + std::to_string(data.size()) + " case=" + std::to_string(cases);
  Other a, b(initial);
  StringBuffer x, y(initial);
  auto run = [&](auto& in, auto& out) -> std::string {
    for (size_t j = 0; j < prefix; ++j) {
      in.put(int(j));
      out.put(int(j));
    }
    in.read(nullptr, int(prefix));
    out.read(nullptr, int(prefix / 2));
    in.write(reinterpret_cast<const char*>(data.data()), data.size());
    out.setLimit(limit);
    try {
      decompress(&in, &out);
    } catch (const std::runtime_error& e) {
      return e.what();
    }
    return {};
  };
  auto error = run(a, b);
  compare(error, run(x, y), "error");
  failures += !error.empty();
  compare(a.rpos, x.rpos, "source");
  compare(b.rpos, y.rpos, "destination");
  compare(b.limit, y.limit, "limit");
  compare(b.al, y.al, "allocation");
  compare(b.size(), y.size(), "output length");
  compareData(b.data(), y.data(), b.size(), "output");
}
static void parser() {
  auto bytes = arch(132127);
  Block valid;
  require(valid.parse(bytes.data(), bytes.size()) && valid.bytes == 132127, "canonical block");
  auto reject = [](const Bytes& b) {
    Block block;
    require(!block.parse(b.data(), b.size()), "ambiguous structure");
    ++refused;
  };
  for (size_t i = 0; i < sizeof(Block::prefix); ++i) {
    bytes[i] ^= 1;
    reject(bytes);
    bytes[i] ^= 1;
  }
  const auto start = size_t(valid.frames - bytes.data());
  for (size_t i : {start - 1, start + 4, bytes.size() - 22, bytes.size() - 1}) {
    bytes[i] ^= 4;
    reject(bytes);
    bytes[i] ^= 4;
  }
  for (size_t i = start; i < bytes.size() - 22;) {
    auto n = Block::length(bytes.data() + i);
    bytes[i] ^= 128;
    reject(bytes);
    bytes[i] ^= 128;
    if (!n)
      break;
    i += 4 + n;
  }
  auto missing = bytes;
  std::fill(missing.begin() + sizeof(Block::prefix), missing.end(), 71);
  reject(missing);
  auto extra = bytes;
  extra.push_back(0);
  reject(extra);
  compareTransfer(extra);
  auto multi = arch(25001, false);
  multi.insert(multi.end(), bytes.begin(), bytes.end());
  reject(multi);
  compareTransfer(multi);
  reject(arch(65537, true, "1"));
  for (unsigned i = 1; i <= 30; ++i) {
    auto trunc = bytes;
    trunc.resize(bytes.size() - i);
    reject(trunc);
    compareTransfer(trunc);
  }
  for (unsigned i = 2; i < 22; ++i) {
    bytes[bytes.size() - i] ^= 0x55;
    compareTransfer(bytes);
  }
  for (unsigned i = 0; i < 3000; ++i) {
    const auto n = gen() % bytes.size();
    Block p;
    require(!p.parse(bytes.data(), n), "prefix of a stored stream");
    ++refused;
  }
}
// Noncanonical but valid frame divisions. The first frame can consist
// solely of the one-byte postprocessor announcement.
static Bytes frames(unsigned count, unsigned initial, unsigned chunk, bool longHeader) {
  Bytes bytes(std::begin(Block::prefix), std::end(Block::prefix));
  if (longHeader)
    bytes.insert(bytes.end(), 65531, 'X');
  bytes.push_back(0);
  if (longHeader)
    bytes.insert(bytes.end(), 8381, 'Y');
  bytes.insert(bytes.end(), {0, 0});
  const auto put = [&](unsigned n) {
    for (int k = 24; k >= 0; k -= 8)
      bytes.push_back(U8(n >> k));
  };
  const auto payload = count + 1;
  for (unsigned i = 0; i < payload;) {
    const unsigned n = std::min(i ? chunk : initial, payload - i);
    put(n);
    for (unsigned j = 0; j < n; ++j, ++i)
      bytes.push_back(i ? U8(gen()) : 0);
  }
  put(0);
  bytes.insert(bytes.end(), {254, 255});
  return bytes;
}
static void framing() {
  for (unsigned n : {16383u, 16384u, 16385u, 65535u, 65536u, 65537u, 191937u}) {
    for (unsigned first : {1u, 2u, 17u, 4097u, 16384u, 65535u}) {
      for (unsigned step : {1u, 127u, 128u, 129u, 65536u, 131072u}) {
        const auto data = frames(n, first, step, step == 127);
        Block p;
        require(p.parse(data.data(), data.size()), "frame layout");
        compare(p.bytes, size_t(n), "payload size");
        ++accepted;
        compareTransfer(data, first, step % 64, n + step % 64);
        compareTransfer(data, 0, 0, n - 1);
      }
    }
  }
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD) && !defined(ZPAQ_A64_NO_BLOCK)
  const auto data = frames(40961, 1, 1234, false);
  Other derived;
  StringBuffer x, y(81920);
  for (StringBuffer* p : {static_cast<StringBuffer*>(&derived), &x})
    p->write(reinterpret_cast<const char*>(data.data()), int(data.size()));
  y.put(0);
  auto* current = y.data();
  const auto check = [&] {
    require(current == y.data() && y.size() == 1 && y.data()[0] == 0,
            "decline modified output");
    require(x.remaining() == data.size() && derived.remaining() == data.size(),
            "decline consumed data");
  };
  require(!Decoder::forwardBlock(&derived, &y), "derived reader");
  require(!Decoder::forwardBlock(&x, &derived), "derived writer");
  require(!Decoder::forwardBlock(&x, &x), "alias");
  require(!Decoder::forwardBlock(nullptr, &y) && !Decoder::forwardBlock(&x, nullptr),
          "no stream");
  y.setLimit(40961);
  require(!Decoder::forwardBlock(&x, &y), "too short");
  check();
  y.setLimit(40962);
  require(Decoder::forwardBlock(&x, &y), "valid preallocated destination");
  require(x.remaining() == 0 && !y.rpos && y.size() == 40962 && current == y.data(),
          "full transfer");
#endif
}

int main() try {
  framing();
  parser();
  for (bool sum : {false, true})
    for (unsigned n : {0u, 1u, 8192u, 16383u, 16384u, 16385u, 32768u, 65534u, 65535u, 65536u,
                       65537u, 131071u, 131072u, 524288u}) {
      auto data = arch(n, sum);
      Block p;
      if (p.parse(data.data(), data.size()))
        ++accepted;
      else
        require(n < 16384, "declined large block");
      for (size_t initial : {0u, 155u, 16384u, 16531u, 65536u, 131072u})
        for (size_t prefix : {0u, 1u, 147u, 17000u}) {
          compareTransfer(data, initial, prefix, prefix + n);
          if (n)
            compareTransfer(data, initial, prefix, prefix + n - 1);
        }
    }
  std::printf("Stored block cases=%u errors=%u accepted=%u rejected=%u OK\n", cases, failures,
              accepted, refused);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
