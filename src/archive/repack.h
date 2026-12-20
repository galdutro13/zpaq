// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/model.h"
#include "archive/options.h"

namespace zpaq {

void checkDestination(const string& archive, const char* destination);
int copyArchive(const Options& options);
int createIndex(const Options& options, const ArchiveState& state, int64_t size);
int repackSelected(const Options& options, ArchiveState& state, int64_t size);

}  // namespace zpaq
