// Independent buffered and live spans. Check every read cursor at EOS and
// after faults, including frame lengths split across the two input spans.
#include "observe.hpp"
#include <algorithm>
#include <array>
using namespace observer;
void libzpaq::error(const char* e) {
  throw std::runtime_error(e);
}
struct Generic : StringBuffer {
  using StringBuffer::StringBuffer;
};
template <class Stream>
struct State {
  Stream src, dst;
  ZPAQL z, post;
  Decoder d{z};
  State(const std::string& encoded, size_t first, int remain, size_t capacity, int prefix,
        int limit)
      : dst(capacity) {
    program(z, {56}, true);
    src.write("abc", 3);
    src.read(nullptr, 3);
    src.write(encoded.data() + first, int(encoded.size() - first));
    d.in = &src;
    d.init();
    d.curr = remain;
    d.rpos = U32(d.buf.size() - first);
    d.wpos = U32(d.buf.size());
    if (first) std::memcpy(&d.buf[d.rpos], encoded.data(), first);
    if (prefix) dst.write("hello", 5);
    if (limit >= 0) dst.setLimit(limit + dst.size());
    post.output = &dst;
  }
  std::string run(bool& forwarded) {
    try {
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD)
      if (d.forwardStored(post)) {
        forwarded = true;
        return "end";
      }
#else
      (void)forwarded;
#endif
      return d.copyUnmodeled(post, -1, false) ? "more" : "end";
    } catch (const std::runtime_error& ex) {
      return ex.what();
    }
  }
};
struct Totals {
  unsigned cases = 0, forwarded = 0, failures = 0;
};
static void one(Totals& s, const std::string& data, size_t first, int n, size_t init, int prefix,
                int limit, bool complete) {
  State<Generic> a(data, first, n, init, prefix, limit);
  State<StringBuffer> b(data, first, n, init, prefix, limit);
  bool slow = false, fast = false;
  auto regular = a.run(slow), test = b.run(fast);
  require(!slow, "subclass optimized");
  compare(regular, test, "result");
  sameDecoder(a.d, b.d);
  compare(a.src.rpos, b.src.rpos, "input");
  compare(a.dst.size(), b.dst.size(), "size");
  compare(a.dst.al, b.dst.al, "capacity");
  compareData(a.dst.c_str(), b.dst.c_str(), a.dst.size(), "output");
  compare(a.post.bufptr, b.post.bufptr, "pending");
  compareData(&a.post.outbuf[0], &b.post.outbuf[0], a.post.bufptr, "pending bytes");
  s.cases++;
  s.forwarded += fast;
  if (regular != "end") {
    require(!fast, "error in direct path");
    ++s.failures;
  }
  if (!complete) require(!fast, "incomplete span");
}
int main() try {
  std::string src(263000, '\0');
  for (auto& c : src) c = char(gen());
  Totals s;
  for (int n : {1, 16383, 16384, 16385, 32768, 65534, 65535, 65536, 65537}) {
    std::string wire = src.substr(0, n);
    auto put = [&](int x) {
      for (int j = 24; j >= 0; j -= 8) wire.push_back(char(x >> j));
    };
    for (int len : {17, 1, 65536, 17, 65532}) {
      put(len);
      wire += src.substr(7, len);
    }
    const int size = n + 17 + 1 + 65536 + 17 + 65532;
    put(0);
    const auto valid = wire.size();
    wire += "trailer";
    for (int first : {0, 1, n - 1, n, n + 1, n + 2, n + 3, n + 4, 65532, 65535, 65536}) {
      if (first > 65536) continue;
      for (size_t init : {0, 16384, 65536, 262144})
        for (int prefix : {0, 5}) {
          location = "stored first=" + std::to_string(first) + " curr=" + std::to_string(n);
          one(s, wire, first, n, init, prefix, size, true);
        }
      for (int limit : {0, 16383, 16384, 65535, size - 1})
        one(s, wire, first, n, 0, 5, limit, true);
    }
    for (int delta : {1, 2, 3, 4, 5, 4100}) {
      auto shortInput = wire.substr(0, valid - delta);
      one(s, shortInput, n / 2, n, 0, 0, -1, false);
    }
    for (int extra : {0, 1, 2, 3, 4}) {
      std::string oneFrame = src.substr(0, n) + std::string(4, '\0') + "tail";
      one(s, oneFrame, std::min(65536, n + extra), n, 0, 0, n, true);
    }
  }
  require(s.failures > 0, "missing limited outputs");
#if defined(ZPAQ_NATIVE_A64) && !defined(ZPAQ_A64_NO_FORWARD)
  require(s.forwarded >= 500, "unused transfer");
#endif
  std::printf(
      "stored cases=%u forwarded=%u errors=%u including split header, read-ahead, output capacity "
      "and early EOF\n",
      s.cases, s.forwarded, s.failures);
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
