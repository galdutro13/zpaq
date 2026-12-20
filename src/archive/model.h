// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

struct Fragment {
  unsigned char sha1[20]{};
  int usize = -2;   // uncompressed size, -1 if unknown, -2 if not initialized
  Fragment() = default;
  Fragment(const char* digest, int size): usize(size) {
    if (digest) memcpy(sha1, digest, sizeof(sha1));
  }
};

struct FileEntry {
  int64_t date = 0;    // decimal YYYYMMDDHHMMSS (UT) or 0 if deleted
  int64_t size = 0;    // size or -1 if unknown
  int64_t attr = 0;    // first 8 attribute bytes
  int64_t data = 0;    // sort key or frags written. -1 = do not write
  vector<unsigned> ptr;
};
using FileMap = map<string, FileEntry>;

struct Block {
  enum class State { READY, WORKING };
  int64_t offset;                 // location in archive
  int64_t usize = -1;             // uncompressed size, -1 for streaming
  int64_t bsize = 0;              // compressed size
  vector<FileMap::iterator> files;
  unsigned start;                 // index of first fragment
  unsigned size = 0;              // number of fragments to decompress
  unsigned frags = 0;             // number of fragments in block
  unsigned extracted = 0;         // number of fragments decompressed OK
  State state = State::READY;
  Block(unsigned s, int64_t o): offset(o), start(s) {}

  bool ready() const { return state==State::READY && size>0 && usize>=0; }
};

struct Version {
  int64_t date = 0;         // date of C block, 0 if streaming
  int64_t lastdate = 0;     // latest date of any block
  int64_t offset = 0;       // start of transaction C block
  int64_t data_offset = 0;  // start of first D block
  int64_t csize = 0;        // size of compressed data, -1 = no index
  int updates = 0;
  int deletes = 0;
  unsigned firstFragment = 0;
};

// All maps and iterators belong to a single archive operation.
// Index zero is reserved in the fragment table and the version history.
struct ArchiveState {
  ArchiveState(): fragments(1), versions(1) {}
  ArchiveState(const ArchiveState&) = delete;
  ArchiveState& operator=(const ArchiveState&) = delete;

  int64_t indexedDataSize = 0;   // total D block size from H blocks
  int64_t declaredDataSize = 0;  // total D block size from C blocks
  bool indexOnly() const noexcept { return indexedDataSize>0 && declaredDataSize==0; }
  vector<Fragment> fragments;
  FileMap entries;               // archived files
  FileMap external;              // local files to add or compare
  vector<Block> blocks;
  vector<Version> versions;
};

}  // namespace zpaq
