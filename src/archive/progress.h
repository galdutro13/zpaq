// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

// Progress sink supplied by the CLI.
void print_progress(int64_t ts, int64_t td, int sum);

}  // namespace zpaq
