// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/model.h"
#include "archive/options.h"
#include "platform/filesystem.h"
#include "platform/threads.h"

namespace zpaq {

// An extract job is a set of blocks with at least one file pointing to them.
// Blocks are extracted in separate threads, set READY -> WORKING.
// A block is extracted to memory up to the last fragment that has a file
// pointing to it. Then the checksums are verified. Then for each file
// pointing to the block, each of the fragments that it points to within
// the block are written in order.

struct ExtractJob {
  std::mutex mutex;            // state, counters and diagnostics
  std::mutex write_mutex;      // output handle and fragment writes
  int job = 0;
  const Options& options;
  ArchiveState& state;
  FileHandle outf;
  FileMap::iterator lastdt;
  double maxMemory = 0;        // peak block memory for the error report
  int64_t total_size = 0;
  int64_t total_done = 0;

  ExtractJob(const Options& o, ArchiveState& s):
      options(o), state(s), lastdt(s.entries.end()) {}

  bool selectBlock(size_t& next);
};

class InputKey;
void decompressThread(ExtractJob& job, const InputKey& key);

}  // namespace zpaq
