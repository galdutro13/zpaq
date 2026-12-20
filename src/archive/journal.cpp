// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/journal.h"
#include "archive/io.h"

namespace zpaq {

// Write a ZPAQ compressed JIDAC block header. Output size should not
// depend on input data.
void writeJidacHeader(libzpaq::Writer *out, int64_t date,
                      int64_t cdata, unsigned htsize) {
  if (!out) return;
  assert(date>=19000000000000LL && date<30000000000000LL);
  StringBuffer is;
  puti<8>(is, cdata);
  libzpaq::compressBlock(&is, out, "0",
      ("jDC"+itos(date, 14)+"c"+itos(htsize, 10)).c_str(), "jDC\x01");
}

// For a metadata-only update, reuse the previously recorded fragment list.
void appendEntry(StringBuffer& is, const string& filename, const FileEntry& entry,
                 const vector<unsigned>& fragments) {
  puti<8>(is, entry.date);
  is.write(filename.c_str(), strlen(filename.c_str()));
  is.put(0);
  if ((entry.attr&255)=='u') {  // POSIX mode
    puti<4>(is, 3);
    puti<3>(is, entry.attr);
  }
  else if ((entry.attr&255)=='w') {  // Preserve the five-byte field when repacking legacy entries.
    puti<4>(is, 5);
    puti<5>(is, entry.attr);
  }
  else puti<4>(is, 0);  // no attributes
  puti<4>(is, fragments.size());  // list of frag pointers
  for (unsigned i=0; i<fragments.size(); ++i)
    puti<4>(is, fragments[i]);
}

}  // namespace zpaq
