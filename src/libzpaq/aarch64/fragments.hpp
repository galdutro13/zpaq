// Clang-assembled leaf fragments. Component operands are validated at emission.
#pragma once
#include "assembler.hpp"

namespace libzpaq::a64 {
class Fragments : public Assembler {
 protected:
  using Assembler::Assembler;
  bool rowStack = false;
  Word i = 0, j = 0, k = 0, rate = 0, mask = 0, mul = 0, wt = 0, bits = 0;
  Word bufbits = 0, rowbits = 0, ssebits = 0, lane = 0;
  static constexpr Word quadIndex(Word index) {
    check(index % 4 == 0, Rejection::alignment);
    return index / 4;
  }
#include "generated.hpp"
};
}  // namespace libzpaq::a64
