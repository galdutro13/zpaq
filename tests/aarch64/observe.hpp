// Only test translation units are compiled with -fno-access-control.
#pragma once
#include "libzpaq/config.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace observer {
using namespace libzpaq;
using Bytes = std::vector<U8>;
inline std::mt19937 gen(715);
inline thread_local std::string location;

[[noreturn]] inline void fail(const std::string& msg) {
  throw std::runtime_error("seed=715 " + location + " " + msg);
}
inline void require(bool ok, const char* field) {
  if (!ok) fail(field);
}

inline void compare(const std::string& left, const std::string& right, const std::string& name) {
  if (left != right) fail(name + " expected=" + left + " observed=" + right);
}

template <class T>
void compare(T left, T right, const std::string& name) {
  if (left != right)
    fail(name + " expected=" + std::to_string(left) + " observed=" + std::to_string(right));
}

template <class T>
void compareData(const T* a, const T* b, size_t n, const std::string& name) {
  if (!n || !std::memcmp(a, b, n * sizeof(T))) return;
  for (size_t i = 0; i < n; ++i) {
    if (a[i] != b[i]) compare(a[i], b[i], name + "[" + std::to_string(i) + "]");
  }
}

template <class T>
void compareTable(Array<T>& a, Array<T>& b, const std::string& name) {
  compare(a.size(), b.size(), name + ".size");
  if (a.size()) compareData(&a[0], &b[0], a.size(), name);
}

inline void sameVM(ZPAQL& a, ZPAQL& b) {
  compare(a.a, b.a, "A");
  compare(a.b, b.b, "B");
  compare(a.c, b.c, "C");
  compare(a.d, b.d, "D");
  compare(a.f, b.f, "F");
  compare(a.pc - a.hbegin, b.pc - b.hbegin, "PC");
  compareTable(a.h, b.h, "H");
  compareTable(a.m, b.m, "M");
  compareTable(a.r, b.r, "R");
  compare(a.bufptr, b.bufptr, "output cursor");
  require(a.bufptr >= 0 && a.bufptr <= a.outbuf.isize() && b.bufptr <= b.outbuf.isize(),
          "invalid output cursor");
  compareData(&a.outbuf[0], &b.outbuf[0], a.bufptr, "pending");
}

inline void sameModel(Predictor& a, Predictor& b, int n) {
  compare(a.c8, b.c8, "c8");
  compare(a.hmap4, b.hmap4, "hmap4");
  compareData(a.h, b.h, n, "h");
  compareData(a.p, b.p, n, "p");
  for (int i = 0; i < n; ++i) {
    auto& u = a.comp[i];
    auto& v = b.comp[i];
    const auto label = "COMP[" + std::to_string(i) + "].";
    compare(u.limit, v.limit, label + "limit");
    compare(u.cxt, v.cxt, label + "cxt");
    compare(u.a, v.a, label + "a");
    compare(u.b, v.b, label + "b");
    compare(u.c, v.c, label + "c");
    compareTable(u.ht, v.ht, label + "ht");
    compareTable(u.cm, v.cm, label + "cm");
    compareTable(u.a16, v.a16, label + "a16");
  }
}

inline void sameEncoder(Encoder& a, Encoder& b, StringBuffer& s, StringBuffer& t) {
  compare(a.low, b.low, "encoder.low");
  compare(a.high, b.high, "encoder.high");
  compare(s.size(), t.size(), "encoded size");
  if (s.size()) compareData(s.c_str(), t.c_str(), s.size(), "encoded");
}

inline void sameDecoder(Decoder& a, Decoder& b) {
  compare(a.low, b.low, "decoder.low");
  compare(a.high, b.high, "decoder.high");
  compare(a.curr, b.curr, "decoder.curr");
  compare(a.rpos, b.rpos, "decoder.rpos");
  compare(a.wpos, b.wpos, "decoder.wpos");
  require(a.rpos <= a.wpos && a.wpos <= a.buf.size() && b.wpos <= b.buf.size(), "read cursor");
  if (a.rpos < a.wpos) compareData(&a.buf[a.rpos], &b.buf[b.rpos], a.wpos - a.rpos, "read-ahead");
}

inline void program(ZPAQL& z, const Bytes& code, bool post = false, U8 hb = 4, U8 mb = 5) {
  require(code.size() <= 65527 && !code.empty(), "observer program size");
  z.clear();
  z.header.resize(code.size() + 512);
  z.cend = post ? 8 : 10;
  z.header[6] = post ? 0 : 1;
  if (!post) {
    z.header[7] = CONS;
    z.header[8] = 130;
  }
  z.hbegin = z.cend + 128;
  z.hend = z.hbegin + int(code.size());
  z.header[post ? 4 : 2] = hb;
  z.header[post ? 5 : 3] = mb;
  const int n = z.hend - z.hbegin + z.cend - 2;
  z.header[0] = U8(n);
  z.header[1] = U8(n >> 8);
  std::memcpy(&z.header[z.hbegin], code.data(), code.size());
  if (post)
    z.initp();
  else
    z.inith();
}

inline void runSteps(ZPAQL& z, U32 input, int budget = 100000) {
  z.pc = z.hbegin;
  z.a = input;
  while (budget-- > 0)
    if (!z.execute()) return;
  fail("interpreter step budget exhausted");
}
}  // namespace observer
