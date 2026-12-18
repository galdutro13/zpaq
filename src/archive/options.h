// ZPAQ 7.15, Matt Mahoney. Public domain. See COPYING.
#pragma once

#include "platform/system.h"

namespace zpaq {

static const int64_t DEFAULT_VERSION=99999999999999LL; // unless -until

// The argument strings are borrowed from argv. Password pointers refer to
// storage owned by this object, which must outlive all worker threads.
struct Options {
  Options(): command(0), all(0), force(false), fragment(6), index(0),
      password(0), noattributes(false), repack(0), new_password(0),
      summary(0), dotest(false), threads(0), date(0), version(DEFAULT_VERSION) {}

  char command;             // command 'a', 'x', or 'l'
  string archive;           // archive name
  vector<string> files;     // filename args
  int all;                  // -all option
  bool force;               // -force option
  int fragment;             // -fragment option
  const char* index;        // index option
  char password_string[32]; // hash of -key argument
  const char* password;     // points to password_string or NULL
  string method;            // default "1"
  bool noattributes;        // -noattributes option
  vector<string> notfiles;  // list of prefixes to exclude
  string nottype;           // -not =...
  vector<string> onlyfiles; // list of prefixes to include
  const char* repack;       // -repack output file
  char new_password_string[32]; // -repack hashed password
  const char* new_password; // points to new_password_string or NULL
  int summary;              // summary option if > 0, detailed if -1
  bool dotest;              // -test option
  int threads;              // default is number of cores
  vector<string> tofiles;   // -to option
  int64_t date;             // now as decimal YYYYMMDDHHMMSS (UT)
  int64_t version;          // version number or 14 digit date

private:
  Options(const Options&);
  void operator=(const Options&);
};

}  // namespace zpaq
