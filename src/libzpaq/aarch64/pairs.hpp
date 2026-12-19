// Two HCOMP programs with no host calls or traps. The full program and
// the paired COMP shape must agree before choosing either specialization.
#pragma once
#include "model.hpp"
#include <cstring>
namespace libzpaq::a64 {
enum class PairProgram : Word { none, lz, order };
inline constexpr Byte orderOne[] = {18, 104, 135, 255, 88, 114, 95,  0,  52,
                                    95, 0,   74,  70,  25, 59,  112, 56, 0};
inline constexpr Byte lzParse[] = {
    18, 104, 135, 255, 88, 114, 7,   1,  223, 0,   47,  4,  71,  111, 63,  22, 223,
    1,  47,  17,  69,  55, 2,   239, 63, 47,  6,   215, 6,  1,   1,   63,  2,  1,
    1,  63,  1,   2,   55, 1,   95,  0,  52,  74,  7,   1,  239, 1,   47,  18, 7,
    2,  231, 64,  47,  4,  68,  60,  63, 6,   215, 6,   60, 7,   1,   60,  63, 6,
    71, 255, 60,  7,   2,  60,  95,  0,  74,  70,  25,  59, 9,   59,  112, 56, 0};
static_assert(sizeof(orderOne) == 18 && orderOne[16] == 56 && sizeof(lzParse) == 85 &&
              lzParse[83] == 56);
// Sizes and references are checked separately by ModelPlan.
inline bool pairShape(ModelBytes model) {
  return model.size() == 7 && model[0] == 2 && model[1] == ICM && model[3] == ISSE &&
         !model[5] && !model[6];
}
inline PairProgram pairProgram(ZPAQL& z) {
  if (z.header.size() < 7 || z.header[6] != 2 || z.hbegin < 0 || z.hend <= z.hbegin ||
      size_t(z.hend) > z.header.size())
    return PairProgram::none;
  const auto n = size_t(z.hend - z.hbegin);
  const auto* code = &z.header[z.hbegin];
  if (n == sizeof orderOne && !std::memcmp(code, orderOne, n))
    return PairProgram::order;
  if (n == sizeof lzParse && !std::memcmp(code, lzParse, n))
    return PairProgram::lz;
  return PairProgram::none;
}
// Neither discriminator overlaps the byte directions, compact/declined
// state or the aligned training entry. H, M and R are bound at each call.
inline constexpr Word pairShift = 27;
inline constexpr int pairMask = 3 << pairShift;
inline constexpr int pairBits(PairProgram program) noexcept {
  return int(Word(program) << pairShift);
}
inline constexpr int trainingMask = (1 << pairShift) - 4;
static_assert(!(pairMask & trainingMask) && !(pairMask & 3));
} // namespace libzpaq::a64
