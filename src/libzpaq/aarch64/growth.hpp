// ZPAQ 7.15. Public domain. See COPYING.
#pragma once
#include <cstddef>
#include <limits>

namespace libzpaq::a64 {

// Predict StringBuffer::lengthen in the order of the original writes.
// An exact fit is allowed. Once growth starts, leave one byte to spare.
// Callers check the total size and write limit before starting the plan.
struct Growth {
  size_t capacity;
  const size_t increment;

  bool through(size_t end) {
    if (end <= capacity) return true;
    do {
      if (capacity > (std::numeric_limits<size_t>::max() - increment) / 2) return false;
      capacity = capacity * 2 + increment;
    } while (end >= capacity);
    return true;
  }
};
}  // namespace libzpaq::a64
