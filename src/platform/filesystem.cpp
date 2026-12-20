// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "platform/filesystem.h"
#include "platform/time.h"
#include <filesystem>
#include <sys/file.h>
#include <sys/stat.h>
#include <utime.h>

namespace zpaq {

void FileHandle::lockForUpdate() const {
  assert(*this);
  if (flock(fileno(file), LOCK_EX | LOCK_NB)!=0)
    error("cannot lock archive for update");
}

// Return true if a file or directory (UTF-8 without trailing /) exists.
bool exists(string filename) {
  if (filename.empty()) return false;
  if (filename.ends_with('/')) filename.pop_back();
  struct stat sb;
  return !lstat(filename.c_str(), &sb);
}

// Only restore the permission bits of native file entries.
void restoreMetadata(const char* filename, int64_t date, int64_t attr) {
  assert(filename);
  if (date>0) {
    struct utimbuf ub;
    ub.actime=time(NULL);
    ub.modtime=unix_time(date);
    utime(filename, &ub);
  }
  if ((attr&255)=='u')
    chmod(filename, attr>>8);
}

// Print file open error and throw exception
void ioerr(const char* msg) {
  perror(msg);
  throw std::runtime_error(msg);
}

bool directoryExists(const string& path) {
  std::error_code ec;
  return std::filesystem::is_directory(path, ec);
}

// A trailing slash includes the directory itself in the parent path.
bool makepath(const string& path, int64_t date, int64_t attr) {
  const auto parent=std::filesystem::path(path).parent_path();
  if (parent.empty()) return true;
  std::error_code ec;
  std::filesystem::create_directories(parent, ec);
  if (ec) {
    fprintf(stderr, "%s: %s\n", path.c_str(), ec.message().c_str());
    return false;
  }
  // Only an explicit directory entry carries directory metadata.
  if (path.ends_with('/') && (date || attr))
    restoreMetadata(path.substr(0, path.size()-1).c_str(), date, attr);
  return true;
}

}  // namespace zpaq
