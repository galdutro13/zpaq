// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"
#include <utility>

namespace zpaq {

// Windows/Linux compatible file type
#ifdef unix
typedef FILE* FP;
constexpr FP FPNULL=nullptr;
using FileMode = const char*;
const char* const RB="rb";
const char* const WB="wb";
const char* const RBPLUS="rb+";
const char* const WBPLUS="wb+";

#else // Windows
typedef HANDLE FP;
const FP FPNULL=INVALID_HANDLE_VALUE;
typedef enum {RB, WB, RBPLUS, WBPLUS} MODE;  // fopen modes
using FileMode = MODE;

FP fopen(const char* filename, MODE mode);
int fclose(FP fp);
size_t fread(void* ptr, size_t size, size_t nobj, FP fp);
size_t fwrite(const void* ptr, size_t size, size_t nobj, FP fp);
int fseeko(FP fp, int64_t offset, int origin);
int64_t ftello(FP fp);
int truncate(const char* filename, int64_t length);
#endif

// Owns one platform file. FILE* and HANDLE have different invalid values.
// release() transfers ownership to the operation that also restores attributes.
class FileHandle {
  FP file = FPNULL;
public:
  FileHandle() = default;
  FileHandle(const char* name, FileMode mode): file(fopen(name, mode)) {}
  FileHandle(const FileHandle&) = delete;
  FileHandle& operator=(const FileHandle&) = delete;
  ~FileHandle() { reset(); }

  FP get() const noexcept { return file; }
  explicit operator bool() const noexcept { return file!=FPNULL; }
  FP release() noexcept { return std::exchange(file, FPNULL); }
  void reset() noexcept {
    if (file!=FPNULL) fclose(release());
  }
  void open(const char* name, FileMode mode) {
    reset();
    file=fopen(name, mode);
  }
};

bool exists(string filename);
bool delete_file(const char* filename);
void printerr(const char* filename);
void close(const char* filename, int64_t date, int64_t attr, FP fp=FPNULL);
void ioerr(const char* msg);
void makepath(string path, int64_t date=0, int64_t attr=0);
string attrToString(int64_t attrib);

// Windows API functions not in Windows XP to be dynamically loaded
#ifndef unix
typedef HANDLE (WINAPI* FindFirstStreamW_t)
                   (LPCWSTR, STREAM_INFO_LEVELS, LPVOID, DWORD);
extern FindFirstStreamW_t findFirstStreamW;
typedef BOOL (WINAPI* FindNextStreamW_t)(HANDLE, LPVOID);
extern FindNextStreamW_t findNextStreamW;
#endif
void initStreams();

}  // namespace zpaq
