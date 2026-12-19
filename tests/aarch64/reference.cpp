// Check the interpreter, single stepping, output and the differential oracle.
#include "observe.hpp"

void libzpaq::error(const char* s) {
  throw std::runtime_error(s);
}
using namespace observer;

static void swaps() {
  int count = 0, compiled = 0;
  for (const std::string name : {"b", "c", "d", "*b", "*c", "*d"}) {
    for (int repeats : {2, 3}) {
      // Includes the reduced x86 regression b= 7 a= 42 b<>a b<>a out halt.
      std::string source = "comp 1 1 2 2 0 hcomp halt pcomp demo ; ";
      if (name[0] == '*') source += "b= 1 c= 2 d= 3 ";
      source += name + "= 7 a= 42 ";
      for (int i = 0; i < repeats; ++i) source += name + "<>a ";
      source += "out halt end";
      location = source;
      ZPAQL h, a, j, b, k, c;
      Compiler ca(source.c_str(), nullptr, h, a, nullptr);
      Compiler cb(source.c_str(), nullptr, j, b, nullptr);
      Compiler cc(source.c_str(), nullptr, k, c, nullptr);
      a.initp();
      b.initp();
      c.initp();
      a.run0(0);
      runSteps(b, 0);
      c.run(0);
      sameVM(a, b);
      sameVM(a, c);
      compare(a.bufptr, 1, "output count");
      compare(int(U8(a.outbuf[0])), repeats == 2 ? 42 : 7, "byte");
      compiled += c.rcode != nullptr;
      ++count;
      std::printf("dest=%s swaps=%d emitted=%u native=%d\n", name.c_str(), repeats,
                  unsigned(U8(a.outbuf[0])), int(c.rcode != nullptr));
    }
  }
  require(count == 12, "swap case count");
#ifdef EXPECT_PCOMP
  require(compiled == count, "PCOMP unexpectedly interpreted");
#endif
}

template <class Check>
static void detect(const char* expected, Check check) {
  try {
    check();
  } catch (const std::runtime_error& e) {
    if (std::strstr(e.what(), expected)) {
      std::printf("expected mismatch: %s\n", e.what());
      return;
    }
    throw;
  }
  fail(std::string("missed mismatch in ") + expected);
}

static void mutations() {
  location = "program=57,56,0 input=42";
  ZPAQL a, b;
  program(a, {57, 56, 0}, true);
  program(b, {57, 56, 0}, true);
  a.run0(42);
  b.run(42);
  sameVM(a, b);
  b.m[17] = 9;
  detect("M[17]", [&] { sameVM(a, b); });
  b.m[17] = 0;
  b.outbuf[0] = 7;
  detect("pending[0]", [&] { sameVM(a, b); });
  b.outbuf[0] = 42;
  b.pc++;
  detect("PC expected=", [&] { sameVM(a, b); });
  --b.pc;
  sameVM(a, b);

  location = "CM bit=0";
  const char* model = "comp 0 0 0 0 1 0 cm 1 2 hcomp halt end";
  ZPAQL x, y, p, q;
  Compiler cx(model, nullptr, x, p, nullptr), cy(model, nullptr, y, q, nullptr);
  Encoder left(x), right(y);
  StringBuffer l, r;
  left.out = &l;
  right.out = &r;
  left.init();
  right.init();
  compare(left.pr.predict0(), right.pr.predict(), "prediction");
  sameModel(left.pr, right.pr, 1);
  ++right.pr.comp[0].cm[1];
  detect("COMP[0].cm[1]", [&] { sameModel(left.pr, right.pr, 1); });
  --right.pr.comp[0].cm[1];
  sameModel(left.pr, right.pr, 1);
  ++right.low;
  detect("encoder.low", [&] { sameEncoder(left, right, l, r); });
  --right.low;
  sameEncoder(left, right, l, r);
  Decoder dec1(x), dec2(y);
  ++dec2.curr;
  detect("decoder.curr", [&] { sameDecoder(dec1, dec2); });
  --dec2.curr;
  sameDecoder(dec1, dec2);
}

int main() try {
  swaps();
  mutations();
  std::puts("12 swap cases and 6 controlled state mutations OK");
  return 0;
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
