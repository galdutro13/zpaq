// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/selection.h"
#include "platform/time.h"
#include "platform/filesystem.h"
#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <memory>
#include <string_view>
#include <sys/stat.h>

namespace zpaq {

// Return true if strings a == b or a+"/" is a prefix of b
// or a ends in "/" and is a prefix of b.
// Match ? in a to any char in b.
// Match * in a to any string in b.
static bool ispath(const char* a, const char* b) {
  const char* suffix=nullptr;
  const char* next=nullptr;
  for (;;) {
    // Compare literal runs and single-byte wildcards directly.
    for (; *a && *a!='*'; ++a, ++b) {
      if (*a==*b) {
        if (*a=='/' && !a[1]) return true;
      }
      else if (*a!='?' || !*b) break;
    }
    if (!*a && (!*b || *b=='/')) return true;
    if (*a=='*') {
      do ++a; while (*a=='*');
      if (!*a) return true;
      suffix=a;
      next=b;
    }
    else if (!suffix) return false;

    // Retry only the suffix following the last star. It can start on
    // either side of a slash, so skip just the impossible first bytes.
    if (*suffix!='?') {
      while (*next && *next!=*suffix) ++next;
    }
    if (!*next) return false;
    if (*suffix=='/' && !suffix[1]) return true;
    a=suffix+1;
    b=++next;
  }
}

// Join names, accounting for a separator on either side of the boundary.
string append_path(string a, std::string_view b) {
  if (b.starts_with('/')) b.remove_prefix(1);
  if (!a.ends_with('/')) a+='/';
  a+=b;
  return a;
}

// Use the same component boundaries in both directions. A directory's
// trailing slash belongs to the suffix, regardless of how the user wrote it.
static bool replacePrefix(std::string_view name, std::string_view from,
                          std::string_view to, string& result) {
  while (from.ends_with('/')) from.remove_suffix(1);
  if (!name.starts_with(from) ||
      (name.size()>from.size() && name[from.size()]!='/')) return false;
  name.remove_prefix(from.size());
  if (!name.empty() && (to.empty() || to.ends_with('/'))) name.remove_prefix(1);
  result=to;
  result.append(name);
  return true;
}

// Rename name using tofiles[]
string renamePath(const Options& options, string name) {
  if (options.files.empty() && !options.tofiles.empty())  // append prefix tofiles[0]
    name=append_path(options.tofiles[0], name);
  else {  // replace prefix files[i] with tofiles[i]
    for (unsigned i=0; i<options.files.size() && i<options.tofiles.size(); ++i) {
      string mapped;
      if (replacePrefix(name, options.files[i], options.tofiles[i], mapped))
        return mapped;
    }
  }
  return name;
}

// Test whether filename and attributes are selected by files, -only, and -not
// If rn then test renamed filename.
bool isSelected(const Options& options, const char* filename, bool rn) {
  string external;
  const auto matches=[&filename](const string& pattern) {
    return ispath(pattern.c_str(), filename);
  };
  if (!options.files.empty()) {
    bool matched=false;
    for (size_t i=0; i<options.files.size() && !matched; ++i) {
      const bool mapped=rn && i<options.tofiles.size();
      // A stripped directory has no internal prefix. An explicit include
      // can still identify a removed child. Without that scope, adding a
      // tree must not turn unrelated archive roots into deletions.
      if (mapped && options.tofiles[i].empty() && *filename && *filename!='/' &&
          (options.command=='l' || !options.onlyfiles.empty())) {
        external=append_path(options.files[i], filename);
        filename=external.c_str();
        matched=true;
        break;
      }
      matched=matches(mapped ? options.tofiles[i] : options.files[i]);
      // -only and -not refer to the name before -to (add and list).
      if (matched && mapped && (!options.onlyfiles.empty() || !options.notfiles.empty())
          && replacePrefix(filename, options.tofiles[i], options.files[i], external))
        filename=external.c_str();
    }
    if (!matched) return false;
  }
  return (options.onlyfiles.empty() || std::ranges::any_of(options.onlyfiles, matches))
      && std::ranges::none_of(options.notfiles, matches);
}

static void addfile(const Options& options, FileMap& external, const string& filename,
                    const struct stat& sb) {
  if (!isSelected(options, filename.c_str(), false)) return;
  FileEntry& d=external[filename];
  d.date=decimal_time(sb.st_mtime);
  d.size=S_ISDIR(sb.st_mode) ? 0 : sb.st_size;
  d.attr=options.noattributes ? 0 : 'u'+(int64_t(sb.st_mode)<<8);
  d.data=0;
}

// Insert external filename (UTF-8 with "/") into entries if selected
// by files, onlyfiles, and notfiles. If filename
// is a directory then also insert its contents.
void scanDirectory(const Options& options, FileMap& external, string filename) {

  // Don't scan directories excluded by -not
  for (unsigned i=0; i<options.notfiles.size(); ++i)
    if (ispath(options.notfiles[i].c_str(), filename.c_str()))
      return;

  // Add regular files and directories
  while (filename.size()>1 && filename.ends_with('/')) filename.pop_back();
  struct stat sb;
  if (!lstat(filename.c_str(), &sb)) {
    if (S_ISREG(sb.st_mode)) addfile(options, external, filename, sb);

    // Traverse directory
    else if (S_ISDIR(sb.st_mode)) {
      addfile(options, external, filename=="/" ? "/" : filename+"/", sb);
      std::unique_ptr<DIR, decltype(&closedir)> dirp(opendir(filename.c_str()), closedir);
      if (!dirp) ioerr(filename.c_str());
      for (;;) {
        errno=0;  // recursion may leave errno set even after success
        auto* dp=readdir(dirp.get());
        if (!dp) {
          if (errno) ioerr(filename.c_str());
          break;
        }
        if (strcmp(".", dp->d_name) && strcmp("..", dp->d_name)) {
          string s=filename;
          if (s!="/") s+="/";
          s+=dp->d_name;
          scanDirectory(options, external, s);
        }
      }
    }
  }
  else if (errno==ENOENT || errno==ENOTDIR)
    perror(filename.c_str());
  else ioerr(filename.c_str());
}

}  // namespace zpaq
