// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"
#include "archive/model.h"

namespace zpaq {

// Return the last complete append position, filling the supplied empty state.
int64_t readArchive(const Options& options, ArchiveState& state,
                    const char* arc, int* errors=0);

}  // namespace zpaq
