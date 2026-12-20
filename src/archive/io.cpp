// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/io.h"
#include "common/decimal.h"
#include <algorithm>
#if defined(ZPAQ_NATIVE_A64) && defined(unix) && !defined(ZPAQ_A64_NO_SINGLE_FILE)
#include <sys/stat.h>
#endif

namespace zpaq {

// Convert non-negative decimal number x to string of at least n digits
string itos(int64_t x, int n) {
  return zpaq_detail::decimal(x, n);
}

// Replace * and ? in fn with part or digits of part
string subpart(string fn, int part) {
  for (int j=fn.size()-1; j>=0; --j) {
    if (fn[j]=='?')
      fn[j]='0'+part%10, part/=10;
    else if (fn[j]=='*')
      fn=fn.substr(0, j)+itos(part)+fn.substr(j+1), part=0;
  }
  return fn;
}

// Like fseeko. If p is out of range then close file.
void InputArchive::seek(int64_t p, int whence) {
  if (!isopen()) return;

  // Compute new offset
  if (whence==SEEK_SET) off=p;
  else if (whence==SEEK_CUR) off+=p;
  else if (whence==SEEK_END) off=ends.back()+p;

  // Optimization for single file to avoid close and reopen
  if (ends.size()==1) {
    fseeko(fp.get(), off, SEEK_SET);
    return;
  }

  // At a boundary select the following nonempty part. Keeping the last
  // part as the sentinel also handles EOF and trailing empty parts.
  const auto it=std::upper_bound(ends.begin(), ends.end()-1, off);
  const size_t index=it-ends.begin();
  if (index!=current) {
    const string next=subpart(fn, index+1);
    fp.open(next.c_str(), RB);
    if (!fp) ioerr(next.c_str());
    current=index;
  }
  fseeko(fp.get(), off-*it, SEEK_END);
}

// Open for input. Decrypt with password and using the salt in the
// first 32 bytes. If filename has wildcards then assume multi-part
// and read their concatenation.

InputArchive::InputArchive(const char* filename, const char* password,
                           const InputKey* prepared):
    off(0), fn(filename) {
  assert(filename);

  // Get file sizes
  const string part0=subpart(filename, 0);
  for (unsigned i=1; ; ++i) {
    const string parti=subpart(filename, i);
    if (i>1 && parti==part0) break;
    FileHandle temporary;
#if defined(ZPAQ_NATIVE_A64) && defined(unix) && !defined(ZPAQ_A64_NO_SINGLE_FILE)
    // A name without part substitutions denotes a single file. Obtain
    // the regular file length from the same descriptor that will read it.
    // Other inputs keep the ordinary size probe and reopen protocol.
    FileHandle& part=parti==part0 ? fp : temporary;
#else
    FileHandle& part=temporary;
#endif
    part.open(parti.c_str(), RB);
    if (!part) {
      // A failed size probe must not be retried as a successful open with
      // no extent. Another reader can release its descriptor in between.
      if (i==1 || exists(parti)) ioerr(parti.c_str());
      break;
    }
#if defined(ZPAQ_NATIVE_A64) && defined(unix) && !defined(ZPAQ_A64_NO_SINGLE_FILE)
    if (&part==&fp) {
      // Decoder supplies its own 64 KiB buffer. Failure to change
      // stdio buffering leaves the same fread() interface in place.
      setvbuf(part.get(), nullptr, _IONBF, 0);
      struct stat st{};
      if (fstat(fileno(part.get()), &st)==0 && S_ISREG(st.st_mode) && st.st_size>=0) {
        ends.push_back(st.st_size);
        break;
      }
    }
#endif
    if (fseeko(part.get(), 0, SEEK_END)) ioerr(parti.c_str());
    const int64_t size=ftello(part.get());
    if (size<0) ioerr(parti.c_str());
    const int64_t start=ends.empty() ? 0 : ends.back();
    ends.push_back(start+size);
    part.reset();
  }

  // Open first part
  const string part1=subpart(filename, 1);
  if (!fp) fp.open(part1.c_str(), RB);
  if (!isopen()) ioerr(part1.c_str());
  assert(fp);

  // Get encryption salt
  if (password) {
    key.password=password;
    if (readField(key.salt.data(), key.salt.size())!=int(key.salt.size()))
      error("cannot read salt");
    // Each reader owns its cipher and file position. Recheck all salt bytes
    // on every open, including a file replaced since the index was read.
    if (prepared && prepared->password==password && prepared->salt==key.salt && prepared->aes)
      key.aes=std::make_unique<libzpaq::AES_CTR>(*prepared->aes);
    else {
      char derived[32];
      libzpaq::stretchKey(derived, password, key.salt.data());
      key.aes=std::make_unique<libzpaq::AES_CTR>(derived, 32, key.salt.data());
    }
    off=32;
  }
}

// Create or update an existing archive or part. If filename is ""
// then keep track of position in off but do not write to disk. Otherwise
// open and encrypt with password if not 0. If the file exists then
// read the salt from the first 32 bytes and off_ must be 0. Otherwise
// encrypt assuming off_ previous bytes, of which the first 32 are salt_.
// If off_ is 0 then write salt_ to the first 32 bytes.

OutputArchive::OutputArchive(const char* filename, const char* password,
    const char* salt_, int64_t off_, bool createOnly): off(off_), ptr(0) {
  assert(filename);
  if (!*filename) return;

  // Open existing file
  char salt[32]={0};
  if (!createOnly) fp.open(filename, RBPLUS);
  if (isopen()) {
    if (off!=0) error("file exists and off > 0");
    if (password) {
      if (fread(salt, 1, 32, fp.get())!=32) error("cannot read salt");
      if (salt_ && memcmp(salt, salt_, 32)) error("salt mismatch");
    }
    seek(0, SEEK_END);
  }

  // Create new file
  else {
    fp.open(filename, WBEXCL);
    if (!isopen()) ioerr(filename);
    if (createOnly) fp.lockForUpdate();
    if (password) {
      if (!salt_) error("salt not specified");
      memcpy(salt, salt_, 32);
      if (off==0 && fwrite(salt, 1, 32, fp.get())!=32) ioerr(filename);
    }
  }

  // Set up encryption
  if (password) {
    char key[32];
    libzpaq::stretchKey(key, password, salt);
    aes=std::make_unique<libzpaq::AES_CTR>(key, 32, salt);
  }
}

}  // namespace zpaq
