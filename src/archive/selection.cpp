// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#include "archive/selection.h"
#include "platform/time.h"
#include "platform/filesystem.h"
#include "platform/encoding.h"
#include <algorithm>
#include <memory>

namespace zpaq {

// In Windows convert upper case to lower case.
inline int tolowerW(int c) {
#ifndef unix
  if (c>='A' && c<='Z') return c-'A'+'a';
#endif
  return c;
}

// Return true if strings a == b or a+"/" is a prefix of b
// or a ends in "/" and is a prefix of b.
// Match ? in a to any char in b.
// Match * in a to any string in b.
// In Windows, not case sensitive.
static bool ispath(const char* a, const char* b) {
  const char* suffix=nullptr;
  const char* next=nullptr;
  for (;;) {
    // Compare literal runs and single-byte wildcards directly.
    for (; *a && *a!='*'; ++a, ++b) {
      if (tolowerW(*a)==tolowerW(*b)) {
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
      while (*next && tolowerW(*next)!=tolowerW(*suffix)) ++next;
    }
    if (!*next) return false;
    if (*suffix=='/' && !suffix[1]) return true;
    a=suffix+1;
    b=++next;
  }
}

// return a/b such that there is exactly one "/" in between, and
// in Windows, any drive letter in b the : is removed and there
// is a "/" after.
string append_path(string a, string b) {
  int na=a.size();
  int nb=b.size();
#ifndef unix
  if (nb>1 && b[1]==':') {  // remove : from drive letter
    if (nb>2 && b[2]!='/') b[1]='/';
    else b=b[0]+b.substr(2), --nb;
  }
#endif
  if (nb>0 && b[0]=='/') b=b.substr(1);
  if (na>0 && a[na-1]=='/') a=a.substr(0, na-1);
  return a+"/"+b;
}

// Rename name using tofiles[]
string renamePath(const Options& options, string name) {
  if (options.files.empty() && !options.tofiles.empty())  // append prefix tofiles[0]
    name=append_path(options.tofiles[0], name);
  else {  // replace prefix files[i] with tofiles[i]
    for (unsigned i=0; i<options.files.size() && i<options.tofiles.size(); ++i) {
      if (name.starts_with(options.files[i]))
        return options.tofiles[i]+name.substr(options.files[i].size());
    }
  }
  return name;
}

// Test whether filename and attributes are selected by files, -only, and -not
// If rn then test renamed filename.
bool isSelected(const Options& options, const char* filename, bool rn) {
  const auto matches=[filename](const string& pattern) {
    return ispath(pattern.c_str(), filename);
  };
  if (!options.files.empty()) {
    bool matched=false;
    for (size_t i=0; i<options.files.size() && !matched; ++i)
      matched=matches(rn && i<options.tofiles.size() ? options.tofiles[i] : options.files[i]);
    if (!matched) return false;
  }
  return (options.onlyfiles.empty() || std::ranges::any_of(options.onlyfiles, matches))
      && std::ranges::none_of(options.notfiles, matches);
}

static void addfile(const Options& options, FileMap& external, string filename,
                    int64_t edate, int64_t esize, int64_t eattr) {
  if (!isSelected(options, filename.c_str(), false)) return;
  FileEntry& d=external[filename];
  d.date=edate;
  d.size=esize;
  d.attr=options.noattributes?0:eattr;
  d.data=0;
}

#ifndef unix
// Return the part of fn up to the last slash
static string path(const string& fn) {
  int n=0;
  for (int i=0; fn[i]; ++i)
    if (fn[i]=='/' || fn[i]=='\\') n=i+1;
  return fn.substr(0, n);
}
#endif

// Insert external filename (UTF-8 with "/") into entries if selected
// by files, onlyfiles, and notfiles. If filename
// is a directory then also insert its contents.
// In Windows, filename might have wildcards like "file.*" or "dir/*"
void scanDirectory(const Options& options, FileMap& external, string filename) {

  // Don't scan diretories excluded by -not
  for (unsigned i=0; i<options.notfiles.size(); ++i)
    if (ispath(options.notfiles[i].c_str(), filename.c_str()))
      return;

#ifdef unix

  // Add regular files and directories
  while (filename.size()>1 && filename[filename.size()-1]=='/')
    filename=filename.substr(0, filename.size()-1);  // remove trailing /
  struct stat sb;
  if (!lstat(filename.c_str(), &sb)) {
    if (S_ISREG(sb.st_mode))
      addfile(options, external, filename, decimal_time(sb.st_mtime), sb.st_size,
              'u'+(sb.st_mode<<8));

    // Traverse directory
    if (S_ISDIR(sb.st_mode)) {
      addfile(options, external, filename=="/" ? "/" : filename+"/", decimal_time(sb.st_mtime),
              0, 'u'+(int64_t(sb.st_mode)<<8));
      std::unique_ptr<DIR, decltype(&closedir)> dirp(opendir(filename.c_str()), closedir);
      if (dirp) {
        while (auto* dp=readdir(dirp.get())) {
          if (strcmp(".", dp->d_name) && strcmp("..", dp->d_name)) {
            string s=filename;
            if (s!="/") s+="/";
            s+=dp->d_name;
            scanDirectory(options, external, s);
          }
        }
      }
      else
        perror(filename.c_str());
    }
  }
  else
    perror(filename.c_str());

#else  // Windows: expand wildcards in filename

  // Expand wildcards
  WIN32_FIND_DATA ffd;
  string t=filename;
  if (t.size()>0 && t[t.size()-1]=='/') t+="*";
  HANDLE h=FindFirstFile(utow(t.c_str()).c_str(), &ffd);
  if (h==INVALID_HANDLE_VALUE
      && GetLastError()!=ERROR_FILE_NOT_FOUND
      && GetLastError()!=ERROR_PATH_NOT_FOUND)
    printerr(t.c_str());
  while (h!=INVALID_HANDLE_VALUE) {

    // For each file, get name, date, size, attributes
    SYSTEMTIME st;
    int64_t edate=0;
    if (FileTimeToSystemTime(&ffd.ftLastWriteTime, &st))
      edate=st.wYear*10000000000LL+st.wMonth*100000000LL+st.wDay*1000000
            +st.wHour*10000+st.wMinute*100+st.wSecond;
    const int64_t esize=ffd.nFileSizeLow+(int64_t(ffd.nFileSizeHigh)<<32);
    const int64_t eattr='w'+(int64_t(ffd.dwFileAttributes)<<8);

    // Ignore links, the names "." and ".." or any unselected file
    t=wtou(ffd.cFileName);
    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT
        || t=="." || t=="..") edate=0;  // don't add
    string fn=path(filename)+t;

    // Save directory names with a trailing / and scan their contents
    // Otherwise, save plain files
    if (edate) {
      if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) fn+="/";
      addfile(options, external, fn, edate, esize, eattr);
      if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        fn+="*";
        scanDirectory(options, external, fn);
      }

      // enumerate alternate streams (Win2003/Vista or later)
      else if (findFirstStreamW && findNextStreamW) {
        WIN32_FIND_STREAM_DATA fsd;
        HANDLE ah=findFirstStreamW(utow(fn.c_str()).c_str(),
            FindStreamInfoStandard, &fsd, 0);
        while (ah!=INVALID_HANDLE_VALUE && findNextStreamW(ah, &fsd))
          addfile(options, external, fn+wtou(fsd.cStreamName), edate,
              fsd.StreamSize.QuadPart, eattr);
        if (ah!=INVALID_HANDLE_VALUE) FindClose(ah);
      }
    }
    if (!FindNextFile(h, &ffd)) {
      if (GetLastError()!=ERROR_NO_MORE_FILES) printerr(fn.c_str());
      break;
    }
  }
  FindClose(h);
#endif
}

}  // namespace zpaq
