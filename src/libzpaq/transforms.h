// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "libzpaq.h"

namespace libzpaq {

// Size estimate for JIT scheduling. Does not consume any input.
#ifdef ZPAQ_JIT_A64
size_t projectedSymbols(const Reader& in, size_t ready);
#endif

// Compress a single segment, applying any requested preprocessing.
void encodeSegment(Compressor& co, StringBuffer* in, int args[]);

}  // namespace libzpaq
