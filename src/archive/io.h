// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/filesystem.h"
#include <array>
#include <memory>
#include <span>

namespace zpaq {

string itos(int64_t x, int n=1);
string subpart(string filename, int part);

// Base of InputArchive and OutputArchive
class ArchiveBase {
protected:
  FileHandle fp;
public:
  bool isopen() const noexcept {return bool(fp);}
};

// The input password hash is owned by the immutable Options of one command.
// Only the reader that parsed the index exports a schedule to that command.
class InputKey {
  friend class InputArchive;
  const char* password=nullptr;
  std::array<char, 32> salt{};
  std::unique_ptr<libzpaq::AES_CTR> aes;
};

// An InputArchive supports encrypted reading
class InputArchive: public ArchiveBase, public libzpaq::Reader {
  InputKey key;
  vector<int64_t> ends;  // exclusive cumulative ends of the archive parts
  size_t current=0;      // zero-based index of the open part
  int64_t off;  // current offset
  string fn;  // filename, possibly multi-part with wildcards
public:

  // Open filename. If password then decrypt input.
  InputArchive(const char* filename, const char* password=nullptr,
               const InputKey* prepared=nullptr);

  InputKey releaseKey() && { return std::move(key); }
  const auto& salt() const noexcept { return key.salt; }

  // Read and return 1 byte or -1 (EOF)
  int get() override {
    error("get() not implemented");
    return -1;
  }

  // Read up to len bytes into obuf at current offset. Return 0..len bytes
  // actually read. 0 indicates EOF.
  int read(char* obuf, int len) override {
    int nr=fread(obuf, 1, len, fp.get());
    if (nr==0) {
      seek(0, SEEK_CUR);
      nr=fread(obuf, 1, len, fp.get());
    }
    if (nr==0) return 0;
    if (key.aes) key.aes->encrypt(obuf, nr, off);
    off+=nr;
    return nr;
  }

  // Fixed-size fields may span multiple parts. Keep read() free to
  // return a partial buffer to streaming callers.
  int readField(char* dst, int length) {
    int used=0;
    while (used<length) {
      const int n=read(dst+used, length-used);
      if (!n) break;
      used+=n;
    }
    return used;
  }

  // Like fseeko()
  void seek(int64_t p, int whence);

  // Like ftello()
  int64_t tell() const noexcept {
    return off;
  }
};

// An Archive is a file supporting encryption
class OutputArchive: public ArchiveBase, public libzpaq::Writer {
  std::unique_ptr<libzpaq::AES_CTR> aes;  // empty for a plaintext archive
  int64_t off;    // preceding multi-part bytes
  unsigned ptr;   // write pointer in buf: 0 <= ptr <= BUFSIZE
  static constexpr unsigned BUFSIZE=1<<16;
  char buf[BUFSIZE];  // I/O buffer
public:

  // Open. If password then encrypt output.
  OutputArchive(const char* filename, const char* password=nullptr,
                const char* salt_=nullptr, int64_t off_=0, bool createOnly=false);

  // Write pending output
  void flush() {
    assert(fp);
    if (!ptr) return;
    if (aes) aes->encrypt(buf, ptr, tell()-ptr+off);
    if (fwrite(buf, 1, ptr, fp.get())!=ptr || writeFailed(fp.get()))
      error("archive write failed");
    ptr=0;
  }

  // Position the next read or write offset to p.
  void seek(int64_t p, int whence) {
    if (fp) {
      flush();
      if (fseeko(fp.get(), p, whence) || writeFailed(fp.get()))
        error("archive seek failed");
    }
    else if (whence==SEEK_SET) off=p;
    else off+=p;  // assume at end
  }

  // Return current file offset.
  int64_t tell() const {
    if (!fp) return off;
    const int64_t position=ftello(fp.get());
    if (position<0) error("cannot determine archive position");
    return position+ptr;
  }

  // Write one byte
  void put(int c) override {
    if (!fp) ++off;
    else {
      if (ptr>=BUFSIZE) flush();
      buf[ptr++]=c;
    }
  }

  // Write ibuf[0..len-1].
  void write(const char* ibuf, int len) override {
    if (!fp) {
      off+=len;
      return;
    }
    if (len<=0) return;
    std::span<const char> input(ibuf, size_t(len));
    while (!input.empty()) {
      // Match put(): flush a full buffer only when another byte arrives.
      if (ptr==BUFSIZE) flush();
      const auto n=std::min(input.size(), sizeof(buf)-ptr);
      memcpy(buf+ptr, input.data(), n);
      ptr+=n;
      input=input.subspan(n);
    }
  }

  // Only explicit close commits the buffered tail. On error, the file
  // owner closes the descriptor without appending any pending bytes.
  void close() {
    if (fp) {
      flush();
      if (!fp.reset()) error("archive close failed");
    }
  }
};

// For libzpaq output to a string less than 64K chars
struct StringWriter: public libzpaq::Writer {
  string s;
  void put(int c) override {
    if (s.size()>=65535) error("string too long");
    s+=char(c);
  }
};

}  // namespace zpaq
