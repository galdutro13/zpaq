// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"
#include <array>

namespace zpaq {

constexpr int64_t DEFAULT_VERSION=99999999999999LL; // unless -until
using PasswordHash = std::array<char, 32>;

// The argument strings are borrowed from argv. Password pointers refer to
// storage owned by this object, which must outlive all worker threads.
struct Options {
  Options() = default;
  Options(const Options&) = delete;
  Options& operator=(const Options&) = delete;

  char command = 0;                 // command 'a', 'x', or 'l'
  string archive;                   // archive name
  vector<string> files;             // filename args
  int all = 0;                      // -all option
  bool force = false;               // -force option
  int fragment = 6;                 // -fragment option
  const char* index = nullptr;      // index option
  PasswordHash password_string{};   // hash of -key argument
  const char* password = nullptr;
  string method;                    // default "1" for add
  int blockExponent = 4;            // block size in MiB is 2^blockExponent
  bool noattributes = false;
  vector<string> notfiles;          // list of prefixes to exclude
  string nottype;                   // -not =...
  vector<string> onlyfiles;         // list of prefixes to include
  const char* repack = nullptr;     // -repack output file
  PasswordHash new_password_string{};
  const char* new_password = nullptr;
  int summary = 0;                  // summary option if > 0, detailed if -1
  bool dotest = false;
  int threads = 0;                  // default is number of cores
  vector<string> tofiles;           // -to option
  int64_t date = 0;                 // now as decimal YYYYMMDDHHMMSS (UT)
  int64_t version = DEFAULT_VERSION;
};

}  // namespace zpaq
