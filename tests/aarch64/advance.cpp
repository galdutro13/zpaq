// The predictor may prepare pure context programs before coding a byte.
// Compare retained state across range resets, output growth and failures.
#include "observe.hpp"
#include <algorithm>
using namespace observer;
void libzpaq::error(const char* msg) {
  throw std::runtime_error(msg);
}
struct Other : StringBuffer {};
static unsigned accepted = 0, failures = 0, denied = 0;
std::string spec(unsigned hh, int models, const std::string& code) {
  std::string text = "comp " + std::to_string(hh) + " 9 0 0 " + std::to_string(models);
  int n = models - 5;
  for (int i = 0; i < n; ++i) {
    text += ' ' + std::to_string(i);
    if (i % 4 == 0)
      text += " icm " + std::to_string(i % 2 == 0 ? 10 : 7);
    else
      text += " isse " + std::to_string(i % 8) + " " + std::to_string(i - 1);
  }
  text += " " + std::to_string(n) + " match 8 9";
  text += " " + std::to_string(n + 1) + " mix 9 0 " + std::to_string(n + 1) + " 24 255";
  text += " " + std::to_string(n + 2) + " mix2 0 0 " + std::to_string(n + 1) + " 24 255";
  text += " " + std::to_string(n + 3) + " sse 10 " + std::to_string(n + 2) + " 4 255";
  text += " " + std::to_string(n + 4) + " mix2 9 " + std::to_string(n + 3) + " " +
          std::to_string(n + 2) + " 24 255";
  return text + " hcomp " + code + " halt end";
}
template <class F> static std::string caught(F f) {
  try {
    f();
    return {};
  } catch (const std::runtime_error& e) {
    return e.what();
  }
}
static void run(unsigned hh, int n, int size, int limit, int warm, const std::string& code,
                bool refuse = false) {
  auto cfg = spec(hh, n, code);
  location = std::to_string(n) + " data=" + std::to_string(size) +
             " limit=" + std::to_string(limit) + " VM=" + code;
  ZPAQL x, y, u, v;
  Compiler ca(cfg.c_str(), nullptr, x, u, nullptr), cb(cfg.c_str(), nullptr, y, v, nullptr);
  Encoder a(x), b(y);
  StringBuffer left(8), right(8);
  a.out = &left;
  b.out = &right;
  a.init();
  b.init();
  x.rcode_size = -1;
  a.pr.pcode_size = -1;
  y.rcode_size = b.pr.pcode_size = 0;
  require(b.pr.bindByte(1), "bind");
  auto check = [&] {
    sameEncoder(a, b, left, right);
    sameModel(a.pr, b.pr, n);
    sameVM(x, y);
    compare(left.al, right.al, "allocation");
  };
  for (int i = 0; i < warm; ++i) {
    a.compress(171);
    b.compress(171);
  }
  check();
  std::string bytes(size, ' ');
  for (char& c : bytes)
    c = char(gen());
  if (limit >= 0) {
    left.setLimit(left.size() + limit);
    right.setLimit(right.size() + limit);
  }
  Other custom;
  b.out = &custom;
  require(!b.advance(bytes.data(), size) && !custom.size(), "subclass");
  b.out = &right;
  check();
  if (refuse || !warm || size < 256 || n > 32) {
    require(!b.advance(bytes.data(), size), "refusal");
    check();
    ++denied;
    return;
  }
  const auto error = caught([&] {
    for (U8 c : bytes)
      a.compress(c);
  });
  bool did = false;
  const auto got = caught([&] { did = b.advance(bytes.data(), size); });
  compare(error, got, "status");
  require(did || !got.empty(), "encoder entry");
  check();
  if (error.empty()) {
    ++accepted;
    a.compress(85);
    b.compress(85);
    a.compress(-1);
    b.compress(-1);
    check();
  } else
    ++failures;
}
int main() try {
  std::string pure = "b-- *b=a d=0 hash *d=a d++ hash *d=a d= 11 hash *d=a";
  for (unsigned hh : {0, 5})
    for (int n : {12, 18, 23, 25, 26, 29, 31, 32, 33})
      for (int size : {255, 256, 511, 1024, 16384})
        run(hh, n, size, -1, 1, pure);
  for (int limit : {0, 1, 2, 3, 4, 8, 31, 32, 33, 35, 36, 37, 64, 127, 255, 512})
    run(3, 18, 1024, limit, 6, pure);
  run(3, 18, 1024, -1, 0, pure);
  run(3, 18, 1024, -1, 1, "out", true);
  run(3, 18, 1024, -1, 1, "a== 17 if error endif", true);
  run(3, 18, 1024, -1, 1, "a== 17 if do forever endif", true);
  require(failures && denied && accepted, "coverage");
  std::printf("history advance %u accepted %u writer failures %u refusals OK\n", accepted,
              failures, denied);
} catch (const std::exception& ex) {
  std::fprintf(stderr, "%s\n", ex.what());
  return 1;
}
