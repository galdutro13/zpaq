// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"
#include "archive/model.h"

namespace zpaq {

class CompressJob;
class FragmentIndex;
class OutputArchive;

// The planning pass orders the candidates. Packing fills in fragment IDs
// and records where each block starts, in queue order.
struct Update {
  vector<FileMap::iterator> candidates;
  vector<unsigned> blocklist;
  int64_t total_size = 0;
  int64_t dedupesize = 0;
  unsigned blocksize = 0;
  unsigned maxFragment = 0;
  unsigned minFragment = 0;
  int errors = 0;
};

void packStreams(const Options& options, Update& update, OutputArchive& out);
void packFragments(const Options& options, ArchiveState& state, Update& update,
                   FragmentIndex& htinv, CompressJob& job);

}  // namespace zpaq
