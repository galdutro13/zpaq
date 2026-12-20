// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"
#include <utility>

namespace zpaq {

// Own the stream and report buffered write failures on explicit close.
class FileHandle {
  FILE* file = nullptr;
public:
  FileHandle() = default;
  FileHandle(const char* name, const char* mode): file(fopen(name, mode)) {}
  FileHandle(const FileHandle&) = delete;
  FileHandle& operator=(const FileHandle&) = delete;
  ~FileHandle() { reset(); }

  FILE* get() const noexcept { return file; }
  void lockForUpdate() const;
  explicit operator bool() const noexcept { return file!=nullptr; }
  bool reset() noexcept {
    return !file || fclose(std::exchange(file, nullptr))==0;
  }
  void open(const char* name, const char* mode) {
    reset();
    file=fopen(name, mode);
  }
};

bool exists(string filename);
void restoreMetadata(const char* filename, int64_t date, int64_t attr);
void ioerr(const char* msg);
bool directoryExists(const string& path);
bool makepath(const string& path, int64_t date=0, int64_t attr=0);

}  // namespace zpaq
