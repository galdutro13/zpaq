// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "libzpaq.h"

namespace libzpaq {

// Resize executable storage. The interpreter build always resets it to zero.
void allocx(U8*& p, int& n, int newsize);

}  // namespace libzpaq
