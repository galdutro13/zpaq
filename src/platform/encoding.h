// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

#ifndef unix
#include "platform/utf16.h"
#endif

namespace zpaq {

void printUTF8(const char* s, FILE* f=stdout);

}  // namespace zpaq
