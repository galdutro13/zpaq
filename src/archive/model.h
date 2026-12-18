// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

// fragment hash table entry
struct Fragment {
  unsigned char sha1[20];  // fragment hash
  int usize;      // uncompressed size, -1 if unknown, -2 if not init
  Fragment(const char* s=0, int u=-2) {
    if (s) memcpy(sha1, s, 20);
    else memset(sha1, 0, 20);
    usize=u;
  }
};

// filename entry
struct FileEntry {
  int64_t date;          // decimal YYYYMMDDHHMMSS (UT) or 0 if deleted
  int64_t size;          // size or -1 if unknown
  int64_t attr;          // first 8 attribute bytes
  int64_t data;          // sort key or frags written. -1 = do not write
  vector<unsigned> ptr;  // fragment list
  FileEntry(): date(0), size(0), attr(0), data(0) {}
};
typedef map<string, FileEntry> FileMap;

// list of blocks to extract
struct Block {
  int64_t offset;       // location in archive
  int64_t usize;        // uncompressed size, -1 if unknown (streaming)
  int64_t bsize;        // compressed size
  vector<FileMap::iterator> files;  // list of files pointing here
  unsigned start;       // index in fragments of first fragment
  unsigned size;        // number of fragments to decompress
  unsigned frags;       // number of fragments in block
  unsigned extracted;   // number of fragments decompressed OK
  enum {READY, WORKING, GOOD, BAD} state;
  Block(unsigned s, int64_t o): offset(o), usize(-1), bsize(0), start(s),
      size(0), frags(0), extracted(0), state(READY) {}
};

// Version info
struct Version {
  int64_t date;          // Date of C block, 0 if streaming
  int64_t lastdate;      // Latest date of any block
  int64_t offset;        // start of transaction C block
  int64_t data_offset;   // start of first D block
  int64_t csize;         // size of compressed data, -1 = no index
  int updates;           // file updates
  int deletes;           // file deletions
  unsigned firstFragment;// first fragment ID
  Version() {memset(this, 0, sizeof(*this));}
};

// All maps and iterators belong to a single archive operation.
// Index zero is reserved in the fragment table and the version history.
struct ArchiveState {
  ArchiveState(): indexedDataSize(0), declaredDataSize(0), fragments(1), versions(1) {}
  int64_t indexedDataSize;     // total D block size from H blocks
  int64_t declaredDataSize;    // total D block size from C blocks
  vector<Fragment> fragments;
  FileMap entries;             // archived files
  FileMap external;            // local files to add or compare
  vector<Block> blocks;
  vector<Version> versions;

private:
  ArchiveState(const ArchiveState&);
  void operator=(const ArchiveState&);
};

}  // namespace zpaq
