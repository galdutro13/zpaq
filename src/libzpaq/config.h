// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "libzpaq.h"
#include <string>

namespace libzpaq {

std::string itos(int64_t x, int n=1);
int lg(unsigned x);
int nbits(unsigned x);
std::string makeConfig(const char* method, int args[]);

}  // namespace libzpaq
