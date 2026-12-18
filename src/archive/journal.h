// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/model.h"

namespace zpaq {

// Append the low N bytes in little-endian order, including 3- and 5-byte attributes.
template<int N>
  requires (N>=1 && N<=8)
inline void puti(libzpaq::StringBuffer& sb, uint64_t x) {
  for (int i=0; i<N; ++i) {
    sb.put(x&255);
    x>>=8;
  }
}

void writeJidacHeader(libzpaq::Writer* out, int64_t date, int64_t cdata, unsigned htsize);
void appendEntry(StringBuffer& is, const string& filename, const FileEntry& entry,
                 const vector<unsigned>& fragments);

}  // namespace zpaq
