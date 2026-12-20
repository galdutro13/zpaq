// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"

namespace zpaq {

void parseArguments(Options& options, int argc, const char** argv);
[[noreturn]] void usage(int threads, int64_t date);

}  // namespace zpaq
