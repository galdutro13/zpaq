// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "libzpaq.h"

namespace libzpaq {

// Compress a single segment, applying any requested preprocessing.
void encodeSegment(Compressor& co, StringBuffer* in, int args[]);

}  // namespace libzpaq
