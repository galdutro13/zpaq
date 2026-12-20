// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/deduplication.h"
#include "platform/filesystem.h"
#include <bit>

namespace zpaq {

// Compute a hash index for sha1[20]
unsigned FragmentIndex::hash(const char* sha1) {
  // A digest need not be aligned. Keep native byte order for the in-memory key.
  unsigned prefix;
  memcpy(&prefix, sha1, sizeof(prefix));
  return prefix & (t.size()-1);
}

// r = fragments, sz = estimated number of fragments needed
FragmentIndex::FragmentIndex(vector<Fragment>& r, size_t sz): htr(r), t(0), htsize(1) {
  const int bits=std::bit_width(sz*3);
  t.resize(1, std::max(0, bits-1));
  update();
}

// Find sha1 in fragments. Return its index or 0 if not found.
unsigned FragmentIndex::find(const char* sha1) {
  unsigned h=hash(sha1);
  for (unsigned i=0; i<t.size(); ++i) {
    if (t[h^i]==0) return 0;
    if (memcmp(sha1, htr[t[h^i]].sha1, 20)==0) return t[h^i];
  }
  return 0;
}

// Update index of fragments. Do not index if fragment size is unknown.
void FragmentIndex::update() {
  char zero[20]={0};
  while (htsize<htr.size()) {
    if (htsize>=t.size()/4*3) {
      t.resize(t.size(), 1);
      htsize=1;
    }
    if (htr[htsize].usize>=0 && memcmp(htr[htsize].sha1, zero, 20)!=0) {
      unsigned h=hash((const char*)htr[htsize].sha1);
      for (unsigned i=0; i<t.size(); ++i) {
        if (t[h^i]==0) {
          t[h^i]=htsize;
          break;
        }
      }
    }
    ++htsize;
  }
}

// Return true if the internal file p
// and external file contents are equal or neither exists.
// If filename is 0 then return true if it is possible to compare.
bool equalFile(const vector<Fragment>& fragments, FileMap::const_iterator p, const char* filename) {

  // test if all fragment sizes and hashes exist
  if (filename==0) {
    static const char zero[20]={0};
    for (unsigned i=0; i<p->second.ptr.size(); ++i) {
      unsigned j=p->second.ptr[i];
      if (j<1 || j>=fragments.size()
          || fragments[j].usize<0 || !memcmp(fragments[j].sha1, zero, 20))
        return false;
    }
    return true;
  }

  // internal or neither file exists
  if (p->second.date==0) return !exists(filename);

  // directories always match
  if (p->first!="" && p->first[p->first.size()-1]=='/')
    return exists(filename);

  // compare sizes
  FileHandle in(filename, "rb");
  if (!in) return false;
  fseeko(in.get(), 0, SEEK_END);
  if (ftello(in.get())!=p->second.size) return false;

  // compare hashes
  fseeko(in.get(), 0, SEEK_SET);
  libzpaq::SHA1 sha1;
  const int BUFSIZE=4096;
  char buf[BUFSIZE];
  for (unsigned i=0; i<p->second.ptr.size(); ++i) {
    unsigned f=p->second.ptr[i];
    if (f<1 || f>=fragments.size() || fragments[f].usize<0) return false;
    for (int j=0; j<fragments[f].usize;) {
      int n=fragments[f].usize-j;
      if (n>BUFSIZE) n=BUFSIZE;
      int r=fread(buf, 1, n, in.get());
      if (r!=n) return false;
      sha1.write(buf, n);
      j+=n;
    }
    if (memcmp(sha1.result(), fragments[f].sha1, 20)!=0) return false;
  }
  if (fread(buf, 1, BUFSIZE, in.get())!=0) return false;
  return true;
}

}  // namespace zpaq
