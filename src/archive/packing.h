// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/options.h"
#include "archive/model.h"

namespace zpaq {

class CompressJob;
class FragmentIndex;

// The planning pass orders the candidates. Packing fills in fragment IDs
// and records where each block starts, in queue order.
struct Update {
  vector<FileMap::iterator> candidates;
  vector<unsigned> blocklist;
  int64_t total_size;
  int64_t dedupesize;
  unsigned blocksize, maxFragment, minFragment;
  int errors;
  Update(): total_size(0), dedupesize(0), blocksize(0), maxFragment(0),
            minFragment(0), errors(0) {}
};

void packStreams(const Options& options, Update& update, CompressJob& job);
void packFragments(const Options& options, ArchiveState& state, Update& update,
                   FragmentIndex& htinv, CompressJob& job);

}  // namespace zpaq
