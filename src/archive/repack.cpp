// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/repack.h"
#include "archive/io.h"
#include "archive/selection.h"
#include "archive/journal.h"
#include "platform/encoding.h"
#include <filesystem>

namespace zpaq {

// Check identity before unlinking an existing destination, including aliases
// and later parts that have not yet been reopened for copying.
void checkDestination(const string& archive, const char* destination) {
  if (!exists(destination)) return;
  const string zero=subpart(archive, 0);
  for (int i=1; ; ++i) {
    const string part=subpart(archive, i);
    if ((i>1 && part==zero) || !exists(part)) break;
#ifdef unix
    const bool same=std::filesystem::equivalent(part, destination);
#else
    const bool same=std::filesystem::equivalent(utow(part.c_str()), utow(destination));
#endif
    if (same) error("output is an input archive part");
  }
}

// Copy at most n bytes from in to out (default all). Return how many copied.
static int64_t copy(libzpaq::Reader& in, libzpaq::Writer& out, uint64_t n=~0ull) {
  const unsigned BUFSIZE=4096;
  int64_t result=0;
  char buf[BUFSIZE];
  while (n>0) {
    int nc=n>BUFSIZE ? BUFSIZE : n;
    int nr=in.read(buf, nc);
    if (nr<1) break;
    out.write(buf, nr);
    result+=nr;
    n-=nr;
  }
  return result;
}

int copyArchive(const Options& options) {
  InputArchive in(options.archive.c_str(), options.password);
  if (options.force) delete_file(options.repack);
  if (exists(options.repack)) error("output file exists");

  // Get key and salt
  char salt[32]={0};
  if (options.new_password) libzpaq::random(salt, 32);

  // Copy
  OutputArchive out(options.repack, options.new_password, salt, 0);
  copy(in, out);
  printUTF8(options.archive.c_str());
  printf(" %1.0f ", in.tell()+.0);
  printUTF8(options.repack);
  printf(" -> %1.0f\n", out.tell()+.0);
  out.close();
  return 0;
}

int createIndex(const Options& options, const ArchiveState& state, int64_t sz) {
  if (state.versions.size()<2) error("no journaling data");
  if (options.force) delete_file(options.index);
  if (exists(options.index)) error("index file exists");

  // Get salt
  InputArchive in(options.archive.c_str(), options.password);
  auto salt=in.salt();
  if (state.versions[1].offset==32) {  // encrypted?
    salt[0]^='7'^'z';  // for index
  }
  OutputArchive out(options.index, options.password, salt.data(), 0);
  for (unsigned i=1; i<state.versions.size(); ++i) {
    if (in.tell()!=state.versions[i].offset) error("I'm lost");

    // Read C block. Assume uncompressed and hash is present
    static char hdr[256]={0};  // Read C block
    int hsize=state.versions[i].data_offset-state.versions[i].offset;
    if (hsize<70 || hsize>255) error("bad C block size");
    if (in.readField(hdr, hsize)!=hsize) error("EOF in header");
    if (hdr[hsize-36]!=9  // size of uncompressed block low byte
        || (hdr[hsize-22]&255)!=253  // start of SHA1 marker
        || (hdr[hsize-1]&255)!=255) {  // end of block marker
      for (int j=0; j<hsize; ++j)
        printf("%d%c", hdr[j]&255, j%10==9 ? '\n' : ' ');
      printf("at %1.0f\n", state.versions[i].offset+.0);
      error("C block in weird format");
    }
    memcpy(hdr+hsize-34,
        "\x00\x00\x00\x00\x00\x00\x00\x00"  // csize = 0
        "\x00\x00\x00\x00"  // compressed data terminator
        "\xfd"  // start of hash marker
        "\x05\xfe\x40\x57\x53\x16\x6f\x12\x55\x59\xe7\xc9\xac\x55\x86"
        "\x54\xf1\x07\xc7\xe9"  // SHA-1('0'*8)
        "\xff", 34);  // EOB
    out.write(hdr, hsize);
    in.seek(state.versions[i].csize, SEEK_CUR);  // skip D blocks
    int64_t end=sz;
    if (i+1<state.versions.size()) end=state.versions[i+1].offset;
    int64_t n=end-in.tell();
    if (copy(in, out, n)!=n) error("EOF");  // copy H and I blocks
  }
  printUTF8(options.index);
  printf(" -> %1.0f\n", out.tell()+.0);
  out.close();
  return 0;
}

int repackSelected(const Options& options, ArchiveState& state, int64_t sz) {
  // Get total D block size
  if (state.versions.size()<2) error("cannot repack streaming archive");
  int64_t csize=0;  // total compressed size of D blocks
  for (unsigned i=0; i<state.blocks.size(); ++i) {
    if (state.blocks[i].bsize<1) error("empty block");
    if (state.blocks[i].size>0) csize+=state.blocks[i].bsize;
  }

  // Open input
  InputArchive in(options.archive.c_str(), options.password);

  // Open output
  if (!options.force && exists(options.repack)) error("repack output exists");
  delete_file(options.repack);
  char salt[32]={0};
  if (options.new_password) libzpaq::random(salt, 32);
  OutputArchive out(options.repack, options.new_password, salt, 0);
  int64_t cstart=out.tell();

  // Write C block using first version date
  writeJidacHeader(&out, state.versions[1].date, -1, 1);
  int64_t dstart=out.tell();

  // Copy only referenced D blocks.
  for (unsigned i=0; i<state.blocks.size(); ++i) {
    if (state.blocks[i].size>0) {
      in.seek(state.blocks[i].offset, SEEK_SET);
      copy(in, out, state.blocks[i].bsize);
    }
  }
  printf("Data %1.0f -> ", csize+.0);
  csize=out.tell()-dstart;
  printf("%1.0f\n", csize+.0);

  // Re-create referenced H blocks using latest date
  for (unsigned i=0; i<state.blocks.size(); ++i) {
    if (state.blocks[i].size>0) {
      StringBuffer is;
      puti<4>(is, state.blocks[i].bsize);
      for (unsigned j=0; j<state.blocks[i].frags; ++j) {
        const unsigned k=state.blocks[i].start+j;
        if (k<1 || k>=state.fragments.size()) error("frag out of range");
        is.write((const char*)state.fragments[k].sha1, 20);
        puti<4>(is, state.fragments[k].usize);
      }
      libzpaq::compressBlock(&is, &out, "0",
          ("jDC"+itos(state.versions.back().date, 14)+"h"
          +itos(state.blocks[i].start, 10)).c_str(),
          "jDC\x01");
    }
  }

  // Append I blocks of selected files
  unsigned dtcount=0;
  StringBuffer is;
  for (FileMap::iterator p=state.entries.begin();; ++p) {
    if (p!=state.entries.end() && p->second.date>0 && p->second.data>=0) {
      string filename=renamePath(options, p->first);
      appendEntry(is, filename, p->second, p->second.ptr);
    }
    if (is.size()>16000 || (is.size()>0 && p==state.entries.end())) {
      libzpaq::compressBlock(&is, &out, "1",
          ("jDC"+itos(state.versions.back().date)+"i"+itos(++dtcount, 10)).c_str(),
          "jDC\x01");
      is.resize(0);
    }
    if (p==state.entries.end()) break;
  }

  // Summarize result
  printUTF8(options.archive.c_str());
  printf(" %1.0f -> ", sz+.0);
  printUTF8(options.repack);
  printf(" %1.0f\n", out.tell()+.0);

  // Rewrite C block
  out.seek(cstart, SEEK_SET);
  writeJidacHeader(&out, state.versions[1].date, csize, 1);
  out.close();
  return 0;
}

}  // namespace zpaq
