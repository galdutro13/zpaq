// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/model.h"

namespace zpaq {

// Append n bytes of x to sb in LSB order
inline void puti(libzpaq::StringBuffer& sb, uint64_t x, int n) {
  for (; n>0; --n) sb.put(x&255), x>>=8;
}

void writeJidacHeader(libzpaq::Writer* out, int64_t date, int64_t cdata, unsigned htsize);
void appendEntry(StringBuffer& is, const string& filename, const FileEntry& entry,
                 const vector<unsigned>& fragments);

}  // namespace zpaq
