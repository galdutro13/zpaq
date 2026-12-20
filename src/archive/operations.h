// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"

namespace zpaq {

int add(Options& options, bool existingHistory);
int extract(const Options& options);
int list(const Options& options);

}  // namespace zpaq
