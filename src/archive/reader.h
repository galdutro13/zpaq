// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"
#include "archive/model.h"

namespace zpaq {

// Apply a decompressed index block. Selected entries own their names and IDs.
void readIndex(const Options& options, ArchiveState& state, const StringBuffer& os,
               int64_t fdate, bool renamed, unsigned& fileCount);

class InputKey;

// Return the last complete append position, filling the supplied empty state.
int64_t readArchive(const Options& options, ArchiveState& state,
                    const char* arc, int* errors=nullptr, InputKey* key=nullptr);

}  // namespace zpaq
