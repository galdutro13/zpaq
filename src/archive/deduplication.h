// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "archive/model.h"

namespace zpaq {

// Maps sha1 -> fragment ID in fragments with known size
class FragmentIndex {
  vector<Fragment>& htr;  // reference to fragments
  libzpaq::Array<unsigned> t;  // sha1 prefix -> index into fragments
  unsigned htsize;  // number of IDs in t

  unsigned hash(const char* sha1);

public:
  FragmentIndex(vector<Fragment>& fragments, size_t estimatedSize);
  unsigned find(const char* sha1);
  void update();
};

bool equalFile(const vector<Fragment>& fragments, FileMap::const_iterator p, const char* filename);

}  // namespace zpaq
